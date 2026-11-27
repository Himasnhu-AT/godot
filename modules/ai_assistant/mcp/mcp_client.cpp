/**************************************************************************/
/*  mcp_client.cpp                                                        */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "mcp_client.h"

#include "../core/ai_types.h"
#include "mcp_types.h"

#include "core/io/json.h"
#include "core/math/math_funcs.h"
#include "core/version.h"

#ifdef UNIX_ENABLED
#include <csignal>
#endif

static bool _mcp_parse_json(const String &p_text, Variant &r_value) {
	Ref<JSON> json;
	json.instantiate();
	if (json->parse(p_text) != OK) {
		return false;
	}
	r_value = json->get_data();
	return true;
}

static String _mcp_tail(const String &p_text, int p_max_chars) {
	const String s = p_text.strip_edges();
	return s.length() > p_max_chars ? "..." + s.substr(s.length() - p_max_chars) : s;
}

///////////////////////////////////////////////////////////////////////////////
// MCPStdioTransport

// Writes of at most PIPE_BUF bytes (512 on macOS) to a non-blocking pipe are atomic: all or nothing.
static constexpr int MCP_PIPE_WRITE_CHUNK = 512;
static constexpr uint64_t MCP_EXIT_CHECK_INTERVAL_USEC = 100000;
// The I/O thread sleeps when the pipes are quiet, doubling the sleep up to the maximum; any data resets it.
static constexpr uint64_t MCP_IDLE_SLEEP_MIN_USEC = 1000;
static constexpr uint64_t MCP_IDLE_SLEEP_MAX_USEC = 20000;
static constexpr uint64_t MCP_REAP_TIMEOUT_USEC = 1000000;

static const char *MCP_PROVIDER_KEY_VARS[] = {
	"ANTHROPIC_API_KEY",
	"OPENAI_API_KEY",
	"GEMINI_API_KEY",
	"GOOGLE_API_KEY",
	"MOONSHOT_API_KEY",
	"OPENROUTER_API_KEY",
	"DEEPSEEK_API_KEY",
	"AI_CUSTOM_API_KEY",
};

// What the I/O thread uses. Owned by the transport while it is open; after close() it sits in
// mcp_closing_processes until its thread has stopped the server.
struct MCPStdioProcess {
	Ref<FileAccess> io;
	Ref<FileAccess> err_pipe;
	ProcessID pid = 0;
	Thread thread;
	SafeFlag stop_requested; // The process exited: read what is left, then end the thread.
	SafeFlag shutdown_requested; // The transport closed: close stdin, stop the process, then end the thread.
	SafeFlag finished;

	Mutex mutex;
	// Guarded by mutex.
	List<CharString> outgoing;
	int outgoing_offset = 0;
	LocalVector<String> incoming_lines;
	String log;
	// I/O thread only.
	LocalVector<uint8_t> line_buffer;
	bool line_overflow = false;

	static void thread_func(void *p_userdata);
	bool pump(); // One round of writes and reads. Returns true if anything happened.
	void drain_reads();
	void stop_process();
	void on_stdout_bytes(const uint8_t *p_data, int p_size);
	void append_log_locked(const String &p_text);
};

// Closed servers that are still being stopped. Main thread only.
static LocalVector<MCPStdioProcess *> mcp_closing_processes;

static void _mcp_collect_closed_processes(bool p_wait) {
	for (uint32_t i = 0; i < mcp_closing_processes.size();) {
		MCPStdioProcess *p = mcp_closing_processes[i];
		if (p_wait || p->finished.is_set()) {
			p->thread.wait_to_finish();
			memdelete(p);
			mcp_closing_processes.remove_at_unordered(i);
		} else {
			i++;
		}
	}
	if (mcp_closing_processes.is_empty()) {
		mcp_closing_processes.reset();
	}
}

static bool _mcp_wait_for_exit(ProcessID p_pid, uint64_t p_timeout_usec) {
	OS *os = OS::get_singleton();
	const uint64_t start = os->get_ticks_usec();
	while (os->is_process_running(p_pid)) {
		if (os->get_ticks_usec() - start >= p_timeout_usec) {
			return false;
		}
		os->delay_usec(10000);
	}
	return true;
}

void MCPStdioProcess::thread_func(void *p_userdata) {
	MCPStdioProcess *self = static_cast<MCPStdioProcess *>(p_userdata);
	uint64_t sleep_usec = MCP_IDLE_SLEEP_MIN_USEC;
	while (!self->stop_requested.is_set() && !self->shutdown_requested.is_set()) {
		if (self->pump()) {
			sleep_usec = MCP_IDLE_SLEEP_MIN_USEC;
			continue;
		}
		OS::get_singleton()->delay_usec(sleep_usec);
		sleep_usec = MIN(sleep_usec * 2, MCP_IDLE_SLEEP_MAX_USEC);
	}
	if (self->shutdown_requested.is_set()) {
		self->stop_process();
	} else {
		// Whatever the process wrote before it exited.
		self->drain_reads();
	}
	self->finished.set();
}

void MCPStdioProcess::stop_process() {
	// Closing the pipes gives the server EOF on stdin, which is how MCP asks a stdio server to exit.
	io.unref();
	err_pipe.unref();
	if (_mcp_wait_for_exit(pid, MCPStdioTransport::EXIT_GRACE_USEC)) {
		return;
	}
#ifdef UNIX_ENABLED
	// The child called setsid(), so it leads its own process group: also stop what it spawned (npx -> node).
	::kill(-(pid_t)pid, SIGTERM);
	if (_mcp_wait_for_exit(pid, MCPStdioTransport::TERM_GRACE_USEC)) {
		return;
	}
	::kill(-(pid_t)pid, SIGKILL);
	_mcp_wait_for_exit(pid, MCP_REAP_TIMEOUT_USEC); // Reaps it.
#else
	OS::get_singleton()->kill(pid);
#endif
}

bool MCPStdioProcess::pump() {
	bool active = false;

	uint8_t chunk[MCP_PIPE_WRITE_CHUNK];
	while (true) {
		int len = 0;
		{
			MutexLock lock(mutex);
			if (outgoing.is_empty()) {
				break;
			}
			const CharString &front = outgoing.front()->get();
			len = MIN(front.length() - outgoing_offset, MCP_PIPE_WRITE_CHUNK);
			memcpy(chunk, front.get_data() + outgoing_offset, len);
		}
		if (len > 0 && !io->store_buffer(chunk, len)) {
			break; // Pipe full: nothing was written, retry next round.
		}
		active = true;
		MutexLock lock(mutex);
		outgoing_offset += len;
		if (outgoing_offset >= outgoing.front()->get().length()) {
			outgoing.pop_front();
			outgoing_offset = 0;
		}
	}

	uint8_t buf[16384];
	for (int i = 0; i < 64; i++) {
		const uint64_t avail = io->get_length();
		if (avail == 0) {
			break;
		}
		const uint64_t got = io->get_buffer(buf, MIN(avail, (uint64_t)sizeof(buf)));
		if (got == 0 || got > sizeof(buf)) {
			break;
		}
		on_stdout_bytes(buf, (int)got);
		active = true;
	}
	for (int i = 0; i < 16; i++) {
		const uint64_t avail = err_pipe->get_length();
		if (avail == 0) {
			break;
		}
		const uint64_t got = err_pipe->get_buffer(buf, MIN(avail, (uint64_t)sizeof(buf)));
		if (got == 0 || got > sizeof(buf)) {
			break;
		}
		String text;
		text.append_utf8((const char *)buf, (int)got);
		MutexLock lock(mutex);
		append_log_locked(text);
		active = true;
	}
	return active;
}

void MCPStdioProcess::drain_reads() {
	for (int i = 0; i < 100; i++) {
		if (!pump()) {
			break;
		}
	}
}

void MCPStdioProcess::on_stdout_bytes(const uint8_t *p_data, int p_size) {
	for (int i = 0; i < p_size; i++) {
		const uint8_t c = p_data[i];
		if (c != '\n') {
			if ((int)line_buffer.size() < MCPStdioTransport::MAX_LINE_BYTES) {
				line_buffer.push_back(c);
			} else if (!line_overflow) {
				line_overflow = true;
				MutexLock lock(mutex);
				append_log_locked("[godot] Dropped a stdout line longer than 64 MiB.\n");
			}
			continue;
		}
		if (!line_overflow && !line_buffer.is_empty()) {
			String line;
			line.append_utf8((const char *)line_buffer.ptr(), line_buffer.size());
			line = line.strip_edges();
			if (!line.is_empty()) {
				MutexLock lock(mutex);
				incoming_lines.push_back(line);
			}
		}
		line_buffer.clear();
		line_overflow = false;
	}
}

void MCPStdioProcess::append_log_locked(const String &p_text) {
	log += p_text;
	if (log.length() > MCPStdioTransport::MAX_LOG_CHARS) {
		log = log.substr(log.length() - MCPStdioTransport::MAX_LOG_CHARS);
	}
}

MCPStdioTransport::MCPStdioTransport(const String &p_command, const Vector<String> &p_args, const Dictionary &p_env) {
	command = p_command;
	args = p_args;
	env = p_env;
}

MCPStdioTransport::~MCPStdioTransport() {
	close();
}

Vector<String> MCPStdioTransport::get_provider_key_vars() {
	Vector<String> ret;
	for (const char *name : MCP_PROVIDER_KEY_VARS) {
		ret.push_back(name);
	}
	return ret;
}

void MCPStdioTransport::finish_shutdowns() {
	_mcp_collect_closed_processes(true);
}

String MCPStdioTransport::get_log() const {
	if (!process) {
		return final_log;
	}
	MutexLock lock(process->mutex);
	return process->log;
}

Error MCPStdioTransport::_spawn(Dictionary &r_info) {
	OS *os = OS::get_singleton();

	// PATH: the command's directory, the configured (or editor) PATH, then common install locations.
	Vector<String> path_dirs;
	path_dirs.push_back(resolved_path.get_base_dir());
#ifdef WINDOWS_ENABLED
	const String path_sep = ";";
#else
	const String path_sep = ":";
#endif
	const String base_path = env.has("PATH") ? String(env["PATH"]) : os->get_environment("PATH");
	for (const String &dir : base_path.split(path_sep, false)) {
		if (!path_dirs.has(dir)) {
			path_dirs.push_back(dir);
		}
	}
	for (const String &dir : MCPClient::get_command_search_dirs()) {
		if (!path_dirs.has(dir)) {
			path_dirs.push_back(dir);
		}
	}

	Vector<String> names;
	Vector<String> values;
	names.push_back("PATH");
	values.push_back(path_sep.join(path_dirs));
	for (const KeyValue<Variant, Variant> &kv : env) {
		const String name = kv.key;
		if (name == "PATH") {
			continue;
		}
		if (name.is_empty() || name.contains_char('=')) {
			error = vformat("Invalid environment variable name '%s'.", name);
			return ERR_INVALID_PARAMETER;
		}
		names.push_back(name);
		values.push_back(kv.value);
	}
	// Provider keys the config does not set explicitly: the server must not inherit them.
	Vector<String> removed;
	for (const char *key : MCP_PROVIDER_KEY_VARS) {
		if (!names.has(key) && os->has_environment(key)) {
			removed.push_back(key);
		}
	}

#ifdef UNIX_ENABLED
	static const char *ENV_PATH = "/usr/bin/env";
	if (FileAccess::exists(ENV_PATH)) {
		// env -u KEY ... -- NAME=value ... command args...: env parses options up to "--", then every argument with
		// a '=' as an assignment, then runs the first one without. So the command must not contain '='.
		if (resolved_path.contains_char('=')) {
			error = vformat("The command path '%s' can't contain '='.", resolved_path);
			return ERR_INVALID_PARAMETER;
		}
		List<String> env_args;
		for (const String &key : removed) {
			env_args.push_back("-u");
			env_args.push_back(key);
		}
		env_args.push_back("--");
		for (int i = 0; i < names.size(); i++) {
			env_args.push_back(names[i] + "=" + values[i]);
		}
		env_args.push_back(resolved_path);
		for (const String &arg : args) {
			env_args.push_back(arg);
		}
		r_info = os->execute_with_pipe(ENV_PATH, env_args, false);
		return OK;
	}
#endif

	// Fallback (Windows): execute_with_pipe() has no environment parameter and the child inherits ours. Set the
	// variables, spawn, then restore the previous values. Main thread only.
	struct SavedVar {
		String name;
		bool had = false;
		String value;
	};
	LocalVector<SavedVar> saved;
	for (int i = 0; i < names.size() + removed.size(); i++) {
		const String name = i < names.size() ? names[i] : removed[i - names.size()];
		SavedVar s;
		s.name = name;
		s.had = os->has_environment(name);
		if (s.had) {
			s.value = os->get_environment(name);
		}
		saved.push_back(s);
		if (i < names.size()) {
			os->set_environment(name, values[i]);
		} else {
			os->unset_environment(name);
		}
	}

	List<String> arg_list;
	for (const String &arg : args) {
		arg_list.push_back(arg);
	}
	r_info = os->execute_with_pipe(resolved_path, arg_list, false);

	for (int i = (int)saved.size() - 1; i >= 0; i--) {
		if (saved[i].had) {
			os->set_environment(saved[i].name, saved[i].value);
		} else {
			os->unset_environment(saved[i].name);
		}
	}
	return OK;
}

Error MCPStdioTransport::open() {
	ERR_FAIL_COND_V_MSG(process != nullptr, ERR_ALREADY_IN_USE, "The MCP stdio transport is already open.");
	_mcp_collect_closed_processes(false);
	OS *os = OS::get_singleton();

	resolved_path = MCPClient::resolve_command(command);
	if (resolved_path.is_empty()) {
		error = vformat("Command not found: '%s'. Searched PATH and %s.", command, String(", ").join(MCPClient::get_command_search_dirs()));
		return ERR_FILE_NOT_FOUND;
	}

	Dictionary info;
	const Error spawn_err = _spawn(info);
	if (spawn_err != OK) {
		return spawn_err;
	}
	if (info.is_empty() || !info.has("stdio") || !info.has("pid")) {
		error = vformat("Could not start '%s'.", resolved_path);
		return ERR_CANT_CREATE;
	}
	Ref<FileAccess> io = info["stdio"];
	Ref<FileAccess> err_pipe = info["stderr"];
	pid = info["pid"];
	if (io.is_null() || err_pipe.is_null()) {
		error = vformat("Could not open the pipes of '%s'.", resolved_path);
		return ERR_CANT_CREATE;
	}
	process = memnew(MCPStdioProcess);
	process->io = io;
	process->err_pipe = err_pipe;
	process->pid = pid;
	alive = true;
	exit_code = 0;
	final_log = String();
	next_exit_check_usec = os->get_ticks_usec() + MCP_EXIT_CHECK_INTERVAL_USEC;
	process->thread.start(MCPStdioProcess::thread_func, process);
	return OK;
}

void MCPStdioTransport::close() {
	alive = false;
	if (!process) {
		return;
	}
	{
		MutexLock lock(process->mutex);
		final_log = process->log;
		process->outgoing.clear();
	}
	// The I/O thread closes stdin and stops the process; nothing here waits for it.
	process->shutdown_requested.set();
	mcp_closing_processes.push_back(process);
	process = nullptr;
	_mcp_collect_closed_processes(false);
}

void MCPStdioTransport::send(const Dictionary &p_message) {
	if (!alive || !process) {
		return;
	}
	const String text = JSON::stringify(p_message, "", false) + "\n";
	MutexLock lock(process->mutex);
	process->outgoing.push_back(text.utf8());
}

void MCPStdioTransport::poll(LocalVector<Variant> &r_messages) {
	if (!process) {
		return;
	}
	OS *os = OS::get_singleton();
	bool exited = false;
	if (alive && os->get_ticks_usec() >= next_exit_check_usec) {
		next_exit_check_usec = os->get_ticks_usec() + MCP_EXIT_CHECK_INTERVAL_USEC;
		if (!os->is_process_running(pid)) {
			// The thread reads what is left in the pipes, then ends.
			process->stop_requested.set();
			process->thread.wait_to_finish();
			exit_code = os->get_process_exit_code(pid);
			alive = false;
			exited = true;
		}
	}

	LocalVector<String> lines;
	{
		MutexLock lock(process->mutex);
		lines = process->incoming_lines;
		process->incoming_lines.clear();
	}
	for (const String &line : lines) {
		Variant v;
		if (_mcp_parse_json(line, v) && (v.get_type() == Variant::DICTIONARY || v.get_type() == Variant::ARRAY)) {
			r_messages.push_back(v);
		} else {
			MutexLock lock(process->mutex);
			process->append_log_locked("[stdout, not JSON-RPC] " + line.left(500) + "\n");
		}
	}

	if (exited) {
		final_log = get_log();
		memdelete(process); // Closes the pipes.
		process = nullptr;
		error = vformat("The server process exited (code %d).", exit_code);
		const String tail = _mcp_tail(final_log, 400);
		if (!tail.is_empty()) {
			error += " stderr: " + tail;
		}
	}
}

///////////////////////////////////////////////////////////////////////////////
// MCPHttpTransport

MCPHttpTransport::MCPHttpTransport(const String &p_url, const Dictionary &p_headers) {
	url = p_url;
	for (const KeyValue<Variant, Variant> &kv : p_headers) {
		const String name = String(kv.key).strip_edges();
		if (name.is_empty()) {
			continue;
		}
		extra_headers.push_back(name + ": " + String(kv.value));
	}
}

MCPHttpTransport::~MCPHttpTransport() {
	close();
}

Error MCPHttpTransport::open() {
	if (!url.begins_with("http://") && !url.begins_with("https://")) {
		error = "Invalid MCP server URL (expected http:// or https://).";
		return ERR_INVALID_PARAMETER;
	}
	alive = true;
	return OK;
}

void MCPHttpTransport::close() {
	for (Request *r : requests) {
		r->stream->cancel();
		memdelete(r);
	}
	requests.clear();
	queued.clear();
	alive = false;
}

bool MCPHttpTransport::_notification_in_flight() const {
	for (const Request *r : requests) {
		if (r->is_notification) {
			return true;
		}
	}
	return false;
}

void MCPHttpTransport::send(const Dictionary &p_message) {
	if (!alive) {
		return;
	}
	// Each message travels on its own connection. Hold messages while a notification (such as
	// notifications/initialized) is in flight so the server sees them in order.
	if (_notification_in_flight() || !queued.is_empty()) {
		queued.push_back(p_message);
		return;
	}
	_start(p_message);
}

void MCPHttpTransport::_start(const Dictionary &p_message) {
	Request *r = memnew(Request);
	r->is_notification = p_message.has("method") && !p_message.has("id");
	if (p_message.has("method") && p_message.has("id")) {
		r->id = p_message["id"];
	}

	AIHttpRequest req;
	req.url = url;
	req.method = HTTPClient::METHOD_POST;
	req.timeout_ms = request_timeout_ms;
	req.headers.push_back("Content-Type: application/json");
	req.headers.push_back("Accept: application/json, text/event-stream");
	if (!session_id.is_empty()) {
		req.headers.push_back(String(MCP_HEADER_SESSION_ID) + ": " + session_id);
	}
	if (!protocol_version.is_empty()) {
		req.headers.push_back(String(MCP_HEADER_PROTOCOL_VERSION) + ": " + protocol_version);
	}
	req.headers.append_array(extra_headers);
	req.body = JSON::stringify(p_message, "", false);

	r->stream.instantiate();
	r->stream->set_threaded(threaded);
	r->stream->start(req); // Failures arrive as a FAILED event.
	requests.push_back(r);
}

void MCPHttpTransport::_deliver(Request *p_request, const String &p_text, LocalVector<Variant> &r_messages) {
	Variant v;
	if (!_mcp_parse_json(p_text, v)) {
		return;
	}
	Array items;
	if (v.get_type() == Variant::ARRAY) {
		items = v;
	} else if (v.get_type() == Variant::DICTIONARY) {
		items.push_back(v);
	} else {
		return;
	}
	for (int i = 0; i < items.size(); i++) {
		if (items[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary d = items[i];
		if (!d.has("method") && (d.has("result") || d.has("error"))) {
			p_request->answered = true;
		}
	}
	r_messages.push_back(v);
}

void MCPHttpTransport::_finish(Request *p_request, const String &p_error, LocalVector<Variant> &r_messages) {
	if (p_request->id.get_type() == Variant::NIL || p_request->answered) {
		return;
	}
	const String message = p_error.is_empty() ? String("The server ended the response without answering the request.") : p_error;
	r_messages.push_back(MCPJsonRpc::make_error(p_request->id, MCP_INTERNAL_ERROR, message));
}

void MCPHttpTransport::poll(LocalVector<Variant> &r_messages) {
	List<Request *>::Element *E = requests.front();
	while (E) {
		List<Request *>::Element *next = E->next();
		Request *r = E->get();
		if (!threaded) {
			r->stream->poll();
		}
		LocalVector<AIHttpEvent> events;
		r->stream->drain(events);
		bool finished = false;
		for (const AIHttpEvent &ev : events) {
			if (finished) {
				break;
			}
			switch (ev.type) {
				case AIHttpEvent::RESPONSE: {
					r->status = ev.status;
					for (const String &h : ev.headers) {
						const int colon = h.find_char(':');
						if (colon <= 0) {
							continue;
						}
						const String name = h.substr(0, colon).strip_edges().to_lower();
						const String value = h.substr(colon + 1).strip_edges();
						if (name == "content-type") {
							r->sse = value.to_lower().contains("text/event-stream");
						} else if (name == String(MCP_HEADER_SESSION_ID).to_lower() && !value.is_empty()) {
							session_id = value;
						}
					}
					if (r->status == 404 && !session_id.is_empty()) {
						alive = false;
						error = "The MCP session expired (HTTP 404).";
					}
				} break;
				case AIHttpEvent::DATA: {
					if (r->sse && r->status < 300) {
						r->parser.feed(ev.data.ptr(), ev.data.size());
						while (r->parser.has_event()) {
							const SSEEvent sse = r->parser.pop_event();
							if (!sse.data.strip_edges().is_empty()) {
								_deliver(r, sse.data, r_messages);
							}
						}
					} else if (r->body.size() < 16 * 1024 * 1024) {
						for (int i = 0; i < ev.data.size(); i++) {
							r->body.push_back(ev.data[i]);
						}
					}
				} break;
				case AIHttpEvent::DONE: {
					String body;
					if (r->sse) {
						r->parser.finish();
						while (r->parser.has_event()) {
							const SSEEvent sse = r->parser.pop_event();
							if (!sse.data.strip_edges().is_empty()) {
								_deliver(r, sse.data, r_messages);
							}
						}
					} else if (!r->body.is_empty()) {
						body.append_utf8((const char *)r->body.ptr(), r->body.size());
						_deliver(r, body, r_messages);
					}
					String err;
					if (r->status >= 400) {
						err = vformat("HTTP %d", r->status);
						const String snippet = body.strip_edges().left(300);
						if (!snippet.is_empty()) {
							err += ": " + snippet;
						}
					}
					_finish(r, err, r_messages);
					finished = true;
				} break;
				case AIHttpEvent::FAILED: {
					_finish(r, ev.error.is_empty() ? String("HTTP request failed.") : ev.error, r_messages);
					finished = true;
				} break;
			}
		}
		if (finished) {
			requests.erase(E);
			memdelete(r);
		}
		E = next;
	}

	while (alive && !queued.is_empty() && !_notification_in_flight()) {
		const Dictionary message = queued.front()->get();
		queued.pop_front();
		_start(message);
	}
}

///////////////////////////////////////////////////////////////////////////////
// MCPClient

MCPClient::MCPClient() {}

MCPClient::~MCPClient() {
	_close_transport();
	pending.clear();
}

String MCPClient::state_to_string(State p_state) {
	switch (p_state) {
		case STATE_DISCONNECTED:
			return "stopped";
		case STATE_CONNECTING:
			return "connecting";
		case STATE_READY:
			return "ready";
		case STATE_ERROR:
			return "error";
	}
	return "error";
}

void MCPClient::set_transport(MCPTransport *p_transport) {
	_close_transport();
	transport = p_transport;
	transport_kind = transport ? transport->get_kind() : String();
}

void MCPClient::set_timeouts(int p_default_ms, int p_tool_call_ms) {
	default_timeout_ms = MAX(1, p_default_ms);
	tool_timeout_ms = MAX(1, p_tool_call_ms);
}

String MCPClient::get_log() const {
	return transport ? transport->get_log() : saved_log;
}

Error MCPClient::connect_to_server() {
	ERR_FAIL_NULL_V_MSG(transport, ERR_UNCONFIGURED, "MCPClient needs a transport before connecting.");
	ERR_FAIL_COND_V(state == STATE_CONNECTING || state == STATE_READY, ERR_ALREADY_IN_USE);

	error = String();
	protocol_version = String();
	server_info = Dictionary();
	server_capabilities = Dictionary();
	instructions = String();
	tools_listing = false;
	tools_refresh_queued = false;
	ready_since_usec = 0;

	const Error err = transport->open();
	if (err != OK) {
		const String why = transport->get_error();
		_fail(why.is_empty() ? String("Could not open the transport.") : why);
		return err;
	}
	state = STATE_CONNECTING;

	Dictionary client_info;
	client_info["name"] = CLIENT_NAME;
	client_info["title"] = "Godot Editor AI";
	client_info["version"] = GODOT_VERSION_FULL_CONFIG;
	Dictionary params;
	params["protocolVersion"] = MCP_LATEST_PROTOCOL_VERSION;
	params["capabilities"] = Dictionary();
	params["clientInfo"] = client_info;
	_send_request(REQUEST_INITIALIZE, "initialize", params, default_timeout_ms);
	return OK;
}

void MCPClient::disconnect_from_server() {
	_close_transport();
	if (state == STATE_CONNECTING || state == STATE_READY) {
		state = STATE_DISCONNECTED;
	}
	ready_since_usec = 0;
	tools_listing = false;
	_fail_pending(vformat("Disconnected from MCP server '%s'.", server_name));
}

void MCPClient::_close_transport() {
	if (!transport) {
		return;
	}
	MCPTransport *t = transport;
	transport = nullptr;
	t->close();
	saved_log = t->get_log();
	memdelete(t);
}

void MCPClient::_fail(const String &p_error) {
	error = p_error;
	state = STATE_ERROR;
	ready_since_usec = 0;
	tools_listing = false;
	_close_transport();
	_fail_pending(p_error);
}

Dictionary MCPClient::_error_response(const String &p_message, int p_code) {
	return MCPJsonRpc::make_error(Variant(), p_code, p_message);
}

void MCPClient::_fail_pending(const String &p_error) {
	if (pending.is_empty()) {
		return;
	}
	LocalVector<int64_t> ids;
	LocalVector<PendingRequest> requests;
	for (const KeyValue<int64_t, PendingRequest> &kv : pending) {
		ids.push_back(kv.key);
		requests.push_back(kv.value);
	}
	pending.clear();
	const Dictionary response = _error_response(p_error);
	for (uint32_t i = 0; i < requests.size(); i++) {
		if (requests[i].kind == REQUEST_TOOL_CALL || requests[i].kind == REQUEST_GENERIC) {
			_complete(ids[i], requests[i], response);
		}
	}
}

void MCPClient::_send(const Dictionary &p_message) {
	if (transport) {
		transport->send(p_message);
	}
}

int64_t MCPClient::_send_request(RequestKind p_kind, const String &p_method, const Dictionary &p_params, int p_timeout_ms, const Callable &p_done) {
	const int64_t id = next_id++;
	PendingRequest req;
	req.kind = p_kind;
	req.method = p_method;
	req.deadline_usec = OS::get_singleton()->get_ticks_usec() + (uint64_t)MAX(1, p_timeout_ms) * 1000;
	req.done = p_done;
	pending.insert(id, req);
	_send(MCPJsonRpc::make_request(id, p_method, p_params));
	return id;
}

void MCPClient::call_tool(const String &p_name, const Dictionary &p_arguments, const Callable &p_done, int p_timeout_ms) {
	if (state != STATE_READY || !transport) {
		const AIToolResult r = AIToolResult::error(vformat("MCP server '%s' is not connected (%s).", server_name, state_to_string(state)));
		if (p_done.is_valid()) {
			p_done.call(r.to_dict());
		}
		return;
	}
	Dictionary params;
	params["name"] = p_name;
	params["arguments"] = normalize_numbers(p_arguments);
	_send_request(REQUEST_TOOL_CALL, "tools/call", params, p_timeout_ms > 0 ? p_timeout_ms : tool_timeout_ms, p_done);
}

void MCPClient::request(const String &p_method, const Dictionary &p_params, const Callable &p_done, int p_timeout_ms) {
	if (!transport || (state != STATE_READY && state != STATE_CONNECTING)) {
		if (p_done.is_valid()) {
			p_done.call(_error_response(vformat("MCP server '%s' is not connected.", server_name)));
		}
		return;
	}
	_send_request(REQUEST_GENERIC, p_method, Dictionary(normalize_numbers(p_params)), p_timeout_ms > 0 ? p_timeout_ms : default_timeout_ms, p_done);
}

bool MCPClient::_id_to_int(const Variant &p_id, int64_t &r_id) {
	switch (p_id.get_type()) {
		case Variant::INT:
			r_id = p_id;
			return true;
		case Variant::FLOAT: {
			const double d = p_id;
			if (Math::is_finite(d) && Math::floor(d) == d) {
				r_id = (int64_t)d;
				return true;
			}
			return false;
		}
		case Variant::STRING: {
			const String s = p_id;
			if (s.is_valid_int()) {
				r_id = s.to_int();
				return true;
			}
			return false;
		}
		default:
			return false;
	}
}

void MCPClient::poll() {
	if (!transport) {
		return;
	}
	LocalVector<Variant> messages;
	transport->poll(messages);
	for (const Variant &m : messages) {
		_handle_message(m);
		if (!transport) {
			return; // A message or a callback closed the connection.
		}
	}
	if (!transport->is_alive()) {
		const String why = transport->get_error();
		_fail(why.is_empty() ? String("The connection to the server was lost.") : why);
		return;
	}

	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	LocalVector<int64_t> expired;
	for (const KeyValue<int64_t, PendingRequest> &kv : pending) {
		if (now >= kv.value.deadline_usec) {
			expired.push_back(kv.key);
		}
	}
	for (const int64_t id : expired) {
		const PendingRequest *found = pending.getptr(id);
		if (!found || !transport) {
			continue;
		}
		const PendingRequest req = *found;
		pending.erase(id);
		const String message = vformat("MCP request '%s' to server '%s' timed out.", req.method, server_name);
		if (req.kind == REQUEST_INITIALIZE || (req.kind == REQUEST_TOOLS_LIST && state == STATE_CONNECTING)) {
			_fail(message);
			return;
		}
		if (req.kind == REQUEST_TOOLS_LIST) {
			_tools_list_ended();
			continue;
		}
		Dictionary cancel_params;
		cancel_params["requestId"] = id;
		cancel_params["reason"] = "Timed out";
		_send(MCPJsonRpc::make_notification("notifications/cancelled", cancel_params));
		_complete(id, req, _error_response(message, MCP_REQUEST_CANCELLED));
	}
}

void MCPClient::_handle_message(const Variant &p_message) {
	if (p_message.get_type() == Variant::ARRAY) {
		const Array batch = p_message;
		for (int i = 0; i < batch.size() && transport; i++) {
			_handle_message(batch[i]);
		}
		return;
	}
	if (p_message.get_type() != Variant::DICTIONARY) {
		return;
	}
	const Dictionary d = p_message;
	if (d.has("method")) {
		if (d.has("id")) {
			_handle_server_request(d);
		} else {
			_handle_notification(d);
		}
	} else if (d.has("id")) {
		_handle_response(d);
	}
}

void MCPClient::_handle_server_request(const Dictionary &p_message) {
	Variant id = p_message["id"];
	if (id.get_type() == Variant::FLOAT) {
		int64_t as_int = 0;
		if (_id_to_int(id, as_int)) {
			id = as_int;
		}
	}
	const String method = p_message["method"];
	if (method == "ping") {
		_send(MCPJsonRpc::make_result(id, Dictionary()));
	} else {
		_send(MCPJsonRpc::make_error(id, MCP_METHOD_NOT_FOUND, "Method not found: " + method));
	}
}

void MCPClient::_handle_notification(const Dictionary &p_message) {
	const String method = p_message["method"];
	if (method == "notifications/tools/list_changed") {
		if (state == STATE_READY || (state == STATE_CONNECTING && !protocol_version.is_empty())) {
			_refresh_tools();
		}
	}
	// Other notifications (logging, progress, resources) are not used by the editor yet.
}

void MCPClient::_handle_response(const Dictionary &p_message) {
	int64_t id = 0;
	if (!_id_to_int(p_message["id"], id)) {
		return;
	}
	const PendingRequest *found = pending.getptr(id);
	if (!found) {
		return; // Late answer to a request that timed out or was cancelled.
	}
	const PendingRequest req = *found;
	pending.erase(id);
	_complete(id, req, p_message);
}

void MCPClient::_request_tools(const String &p_cursor) {
	tools_listing = true;
	Dictionary params;
	if (!p_cursor.is_empty()) {
		params["cursor"] = p_cursor;
	}
	_send_request(REQUEST_TOOLS_LIST, "tools/list", params, default_timeout_ms);
}

void MCPClient::_refresh_tools() {
	if (tools_listing) {
		tools_refresh_queued = true;
		return;
	}
	tools_accum = Array();
	tools_pages = 0;
	_request_tools(String());
}

// A tools/list ended (answered, failed or timed out): run the refresh that was asked for meanwhile.
void MCPClient::_tools_list_ended() {
	tools_listing = false;
	if (tools_refresh_queued) {
		tools_refresh_queued = false;
		_refresh_tools();
	}
}

void MCPClient::_complete(int64_t p_id, const PendingRequest &p_request, const Dictionary &p_response) {
	const bool is_error = p_response.has("error");
	String error_text;
	if (is_error) {
		const Variant err_v = p_response["error"];
		if (err_v.get_type() == Variant::DICTIONARY) {
			const Dictionary err = err_v;
			error_text = String(err.get("message", "Unknown error"));
			if (err.has("code")) {
				error_text += vformat(" (code %d)", (int64_t)err["code"]);
			}
		} else {
			error_text = String(err_v);
		}
	}

	switch (p_request.kind) {
		case REQUEST_INITIALIZE: {
			if (is_error) {
				_fail("initialize failed: " + error_text);
				return;
			}
			const Dictionary result = p_response.get("result", Dictionary());
			const String version = result.get("protocolVersion", String());
			bool supported = false;
			for (const char *v : MCP_PROTOCOL_VERSIONS) {
				if (version == v) {
					supported = true;
				}
			}
			if (!supported) {
				_fail(vformat("The server uses an unsupported MCP protocol version '%s'.", version));
				return;
			}
			protocol_version = version;
			server_info = result.get("serverInfo", Dictionary());
			server_capabilities = result.get("capabilities", Dictionary());
			instructions = result.get("instructions", String());
			transport->set_protocol_version(protocol_version);
			_send(MCPJsonRpc::make_notification("notifications/initialized"));
			if (server_capabilities.has("tools")) {
				_refresh_tools();
			} else {
				tools = Array();
				tools_version++;
				state = STATE_READY;
				ready_since_usec = OS::get_singleton()->get_ticks_usec();
			}
		} break;

		case REQUEST_TOOLS_LIST: {
			if (is_error) {
				if (state == STATE_CONNECTING) {
					tools_listing = false;
					_fail("tools/list failed: " + error_text);
					return;
				}
				_tools_list_ended();
				return;
			}
			const Dictionary result = p_response.get("result", Dictionary());
			const Array page = result.get("tools", Array());
			for (int i = 0; i < page.size(); i++) {
				if (page[i].get_type() == Variant::DICTIONARY && !String(Dictionary(page[i]).get("name", String())).is_empty()) {
					tools_accum.push_back(page[i]);
				}
			}
			tools_pages++;
			const Variant cursor = result.get("nextCursor", Variant());
			if (cursor.get_type() == Variant::STRING && !String(cursor).is_empty() && tools_pages < MAX_TOOL_PAGES) {
				_request_tools(cursor);
				return;
			}
			tools = tools_accum;
			tools_accum = Array();
			tools_version++;
			if (state == STATE_CONNECTING) {
				state = STATE_READY;
				ready_since_usec = OS::get_singleton()->get_ticks_usec();
			}
			_tools_list_ended();
		} break;

		case REQUEST_TOOL_CALL: {
			AIToolResult r;
			if (is_error) {
				r = AIToolResult::error(vformat("MCP server '%s' returned an error: %s", server_name, error_text));
			} else if (p_response.get("result", Variant()).get_type() == Variant::DICTIONARY) {
				r = AIToolResult::from_mcp(p_response["result"]);
			} else {
				r = AIToolResult::error(vformat("MCP server '%s' returned an invalid tools/call result.", server_name));
			}
			if (p_request.done.is_valid()) {
				p_request.done.call(r.to_dict());
			}
		} break;

		case REQUEST_GENERIC: {
			if (p_request.done.is_valid()) {
				p_request.done.call(p_response);
			}
		} break;
	}
}

Vector<String> MCPClient::get_command_search_dirs() {
	Vector<String> dirs;
#ifdef WINDOWS_ENABLED
	const String app_data = OS::get_singleton()->get_environment("APPDATA");
	if (!app_data.is_empty()) {
		dirs.push_back(app_data.path_join("npm"));
	}
#else
	dirs.push_back("/opt/homebrew/bin");
	dirs.push_back("/usr/local/bin");
	dirs.push_back("/usr/bin");
	dirs.push_back("/bin");
	const String home = OS::get_singleton()->get_environment("HOME");
	if (!home.is_empty()) {
		dirs.push_back(home.path_join(".local/bin"));
		dirs.push_back(home.path_join(".cargo/bin"));
		dirs.push_back(home.path_join(".bun/bin"));
		dirs.push_back(home.path_join(".volta/bin"));
	}
#endif
	return dirs;
}

String MCPClient::resolve_command(const String &p_command) {
	String cmd = p_command.strip_edges();
	if (cmd.is_empty()) {
		return String();
	}
	OS *os = OS::get_singleton();
	if (cmd.begins_with("~/")) {
		cmd = os->get_environment("HOME").path_join(cmd.substr(2));
	}
	if (cmd.contains_char('/') || cmd.contains_char('\\')) {
		return FileAccess::exists(cmd) ? cmd : String();
	}

#ifdef WINDOWS_ENABLED
	const String path_sep = ";";
	Vector<String> suffixes = { "", ".exe", ".cmd", ".bat" };
#else
	const String path_sep = ":";
	Vector<String> suffixes = { "" };
#endif
	Vector<String> dirs = os->get_environment("PATH").split(path_sep, false);
	dirs.append_array(get_command_search_dirs());
	for (const String &dir : dirs) {
		if (dir.is_empty()) {
			continue;
		}
		for (const String &suffix : suffixes) {
			const String candidate = dir.path_join(cmd + suffix);
			if (FileAccess::exists(candidate)) {
				return candidate;
			}
		}
	}
	return String();
}

Variant MCPClient::normalize_numbers(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::FLOAT: {
			const double d = p_value;
			if (Math::is_finite(d) && Math::floor(d) == d && Math::abs(d) < 9007199254740992.0) {
				return (int64_t)d;
			}
			return p_value;
		}
		case Variant::DICTIONARY: {
			const Dictionary src = p_value;
			Dictionary out;
			for (const KeyValue<Variant, Variant> &kv : src) {
				out[kv.key] = normalize_numbers(kv.value);
			}
			return out;
		}
		case Variant::ARRAY: {
			const Array src = p_value;
			Array out;
			for (int i = 0; i < src.size(); i++) {
				out.push_back(normalize_numbers(src[i]));
			}
			return out;
		}
		default:
			return p_value;
	}
}
