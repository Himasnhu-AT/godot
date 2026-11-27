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

MCPStdioTransport::MCPStdioTransport(const String &p_command, const Vector<String> &p_args, const Dictionary &p_env) {
	command = p_command;
	args = p_args;
	env = p_env;
}

MCPStdioTransport::~MCPStdioTransport() {
	close();
}

void MCPStdioTransport::_thread_func(void *p_userdata) {
	MCPStdioTransport *self = static_cast<MCPStdioTransport *>(p_userdata);
	while (!self->stop_requested.is_set()) {
		if (!self->_pump()) {
			OS::get_singleton()->delay_usec(2000);
		}
	}
	// Whatever the process wrote before it exited.
	self->_drain_reads();
}

bool MCPStdioTransport::_pump() {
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
		_on_stdout_bytes(buf, (int)got);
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
		_append_log_locked(text);
		active = true;
	}
	return active;
}

void MCPStdioTransport::_drain_reads() {
	for (int i = 0; i < 100; i++) {
		if (!_pump()) {
			break;
		}
	}
}

void MCPStdioTransport::_on_stdout_bytes(const uint8_t *p_data, int p_size) {
	for (int i = 0; i < p_size; i++) {
		const uint8_t c = p_data[i];
		if (c != '\n') {
			if ((int)line_buffer.size() < MAX_LINE_BYTES) {
				line_buffer.push_back(c);
			} else if (!line_overflow) {
				line_overflow = true;
				MutexLock lock(mutex);
				_append_log_locked("[godot] Dropped a stdout line longer than 64 MiB.\n");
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

void MCPStdioTransport::_append_log_locked(const String &p_text) {
	log += p_text;
	if (log.length() > MAX_LOG_CHARS) {
		log = log.substr(log.length() - MAX_LOG_CHARS);
	}
}

String MCPStdioTransport::get_log() const {
	MutexLock lock(mutex);
	return log;
}

Error MCPStdioTransport::open() {
	ERR_FAIL_COND_V_MSG(process_started, ERR_ALREADY_IN_USE, "The MCP stdio transport is already open.");
	OS *os = OS::get_singleton();

	resolved_path = MCPClient::resolve_command(command);
	if (resolved_path.is_empty()) {
		error = vformat("Command not found: '%s'. Searched PATH and %s.", command, String(", ").join(MCPClient::get_command_search_dirs()));
		return ERR_FILE_NOT_FOUND;
	}

	// execute_with_pipe() has no environment parameter: the child inherits ours. Set the requested variables,
	// spawn, then restore the previous values. Main thread only.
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

	struct SavedVar {
		String name;
		bool had = false;
		String value;
	};
	LocalVector<SavedVar> saved;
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
	for (int i = 0; i < names.size(); i++) {
		SavedVar s;
		s.name = names[i];
		s.had = os->has_environment(names[i]);
		if (s.had) {
			s.value = os->get_environment(names[i]);
		}
		saved.push_back(s);
		os->set_environment(names[i], values[i]);
	}

	List<String> arg_list;
	for (const String &arg : args) {
		arg_list.push_back(arg);
	}
	const Dictionary info = os->execute_with_pipe(resolved_path, arg_list, false);

	for (int i = (int)saved.size() - 1; i >= 0; i--) {
		if (saved[i].had) {
			os->set_environment(saved[i].name, saved[i].value);
		} else {
			os->unset_environment(saved[i].name);
		}
	}

	if (info.is_empty() || !info.has("stdio") || !info.has("pid")) {
		error = vformat("Could not start '%s'.", resolved_path);
		return ERR_CANT_CREATE;
	}
	io = info["stdio"];
	err_pipe = info["stderr"];
	pid = info["pid"];
	if (io.is_null() || err_pipe.is_null()) {
		error = vformat("Could not open the pipes of '%s'.", resolved_path);
		io.unref();
		err_pipe.unref();
		return ERR_CANT_CREATE;
	}
	process_started = true;
	alive = true;
	exit_code = 0;
	next_exit_check_usec = os->get_ticks_usec() + MCP_EXIT_CHECK_INTERVAL_USEC;
	stop_requested.clear();
	thread.start(_thread_func, this);
	return OK;
}

void MCPStdioTransport::_stop_thread() {
	if (thread.is_started()) {
		stop_requested.set();
		thread.wait_to_finish();
	}
}

void MCPStdioTransport::_end_process() {
	if (!process_started) {
		return;
	}
	process_started = false;
	OS *os = OS::get_singleton();
	// Closing the pipes gives the server EOF on stdin, which is how MCP asks a stdio server to exit.
	io.unref();
	err_pipe.unref();
	const uint64_t start = os->get_ticks_usec();
	bool running = os->is_process_running(pid);
	while (running && os->get_ticks_usec() - start < 300000) {
		os->delay_usec(10000);
		running = os->is_process_running(pid);
	}
	if (!running) {
		return;
	}
#ifdef UNIX_ENABLED
	// The child called setsid(), so it leads its own process group: also stop what it spawned (npx -> node).
	::kill(-(pid_t)pid, SIGTERM);
	const uint64_t term_start = os->get_ticks_usec();
	while (running && os->get_ticks_usec() - term_start < 300000) {
		os->delay_usec(10000);
		running = os->is_process_running(pid);
	}
	if (running) {
		::kill(-(pid_t)pid, SIGKILL);
	}
#endif
	if (running) {
		os->kill(pid);
	}
}

void MCPStdioTransport::close() {
	_stop_thread();
	_end_process();
	alive = false;
	MutexLock lock(mutex);
	outgoing.clear();
	outgoing_offset = 0;
}

void MCPStdioTransport::send(const Dictionary &p_message) {
	if (!alive) {
		return;
	}
	const String text = JSON::stringify(p_message, "", false) + "\n";
	MutexLock lock(mutex);
	outgoing.push_back(text.utf8());
}

void MCPStdioTransport::poll(LocalVector<Variant> &r_messages) {
	OS *os = OS::get_singleton();
	if (alive && process_started && os->get_ticks_usec() >= next_exit_check_usec) {
		next_exit_check_usec = os->get_ticks_usec() + MCP_EXIT_CHECK_INTERVAL_USEC;
		if (!os->is_process_running(pid)) {
			_stop_thread(); // Reads what is left in the pipes first.
			exit_code = os->get_process_exit_code(pid);
			process_started = false;
			io.unref();
			err_pipe.unref();
			alive = false;
			error = vformat("The server process exited (code %d).", exit_code);
			const String tail = _mcp_tail(get_log(), 400);
			if (!tail.is_empty()) {
				error += " stderr: " + tail;
			}
		}
	}

	LocalVector<String> lines;
	{
		MutexLock lock(mutex);
		lines = incoming_lines;
		incoming_lines.clear();
	}
	for (const String &line : lines) {
		Variant v;
		if (_mcp_parse_json(line, v) && (v.get_type() == Variant::DICTIONARY || v.get_type() == Variant::ARRAY)) {
			r_messages.push_back(v);
		} else {
			MutexLock lock(mutex);
			_append_log_locked("[stdout, not JSON-RPC] " + line.left(500) + "\n");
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
			tools_listing = false;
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
				tools_listing = false;
				if (state == STATE_CONNECTING) {
					_fail("tools/list failed: " + error_text);
				}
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
			tools_listing = false;
			tools = tools_accum;
			tools_accum = Array();
			tools_version++;
			if (state == STATE_CONNECTING) {
				state = STATE_READY;
				ready_since_usec = OS::get_singleton()->get_ticks_usec();
			}
			if (tools_refresh_queued) {
				tools_refresh_queued = false;
				_refresh_tools();
			}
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
