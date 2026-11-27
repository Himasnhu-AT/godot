/**************************************************************************/
/*  mcp_stdio_bridge.cpp                                                  */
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

#include "mcp_stdio_bridge.h"

#include "../core/ai_instance_registry.h"
#include "../net/sse_parser.h"
#include "mcp_protocol.h"
#include "mcp_types.h"

#include "core/config/project_settings.h"
#include "core/io/http_client.h"
#include "core/io/json.h"
#include "core/os/os.h"

#include <cstdio>
#include <cstring>

static constexpr int64_t MCP_BRIDGE_MAX_LINE = 16 * 1024 * 1024;
static constexpr uint64_t MCP_BRIDGE_CONNECT_TIMEOUT_USEC = 5 * 1000000ULL;

// stdout carries the protocol; diagnostics go to stderr.
static void _log(const String &p_message) {
	OS::get_singleton()->printerr("Godot MCP bridge: %s\n", p_message.utf8().get_data());
}

String MCPStdioBridge::get_no_editor_message() {
	return "No running Godot editor with the MCP server was found. Open the project in the Godot editor with the MCP server "
		   "enabled (Editor Settings > AI Assistant > MCP Server > Enabled), or start it with "
		   "\"godot --editor --path <project> --mcp-port 6570\". To target a specific server, set GODOT_MCP_URL and GODOT_MCP_TOKEN.";
}

bool MCPStdioBridge::parse_url(const String &p_url, String &r_host, int &r_port, String &r_path) {
	const String url = p_url.strip_edges();
	if (!url.begins_with("http://")) {
		return false;
	}
	String rest = url.substr(7);
	const int slash = rest.find_char('/');
	r_path = slash >= 0 ? rest.substr(slash) : String("/");
	String hostport = slash >= 0 ? rest.substr(0, slash) : rest;
	if (hostport.is_empty() || hostport.contains_char('@')) {
		return false;
	}
	r_port = 80;
	if (hostport.begins_with("[")) {
		const int close = hostport.find_char(']');
		if (close < 0) {
			return false;
		}
		r_host = hostport.substr(1, close - 1);
		const String tail = hostport.substr(close + 1);
		if (tail.begins_with(":")) {
			r_port = tail.substr(1).to_int();
		} else if (!tail.is_empty()) {
			return false;
		}
	} else {
		const int colon = hostport.rfind_char(':');
		if (colon >= 0) {
			r_host = hostport.substr(0, colon);
			const String port_str = hostport.substr(colon + 1);
			if (!port_str.is_valid_int()) {
				return false;
			}
			r_port = port_str.to_int();
		} else {
			r_host = hostport;
		}
	}
	return !r_host.is_empty() && r_port > 0 && r_port <= 65535;
}

void MCPStdioBridge::_write_line(const String &p_line) {
	const CharString utf8 = p_line.utf8();
	MutexLock lock(out_mutex);
	fwrite(utf8.get_data(), 1, utf8.length(), stdout);
	fputc('\n', stdout);
	fflush(stdout);
}

void MCPStdioBridge::_write_error(const Variant &p_id, int p_code, const String &p_message) {
	_write_line(JSON::stringify(MCPJsonRpc::make_error(p_id, p_code, p_message)));
}

void MCPStdioBridge::_reader_func(void *p_userdata) {
	MCPStdioBridge *bridge = static_cast<MCPStdioBridge *>(p_userdata);
	static constexpr int BUF_SIZE = 65536;
	char *buf = (char *)memalloc(BUF_SIZE);
	Vector<char> acc;
	bool discarding = false;
	while (!bridge->exiting.is_set()) {
		if (!fgets(buf, BUF_SIZE, stdin)) {
			break; // EOF or error.
		}
		const int n = (int)strlen(buf);
		const bool complete = n > 0 && buf[n - 1] == '\n';
		if (!discarding) {
			const int old = acc.size();
			acc.resize(old + n);
			memcpy(acc.ptrw() + old, buf, n);
			if (acc.size() > MCP_BRIDGE_MAX_LINE) {
				discarding = true;
				acc.clear();
				_log("dropped an input line longer than 16 MiB.");
			}
		}
		if (complete) {
			if (!discarding && !acc.is_empty()) {
				const String line = String::utf8(acc.ptr(), acc.size()).strip_edges();
				if (!line.is_empty()) {
					MutexLock lock(bridge->queue_mutex);
					bridge->inbox.push_back(line);
				}
			}
			acc.clear();
			discarding = false;
		}
	}
	if (!discarding && !acc.is_empty()) {
		const String line = String::utf8(acc.ptr(), acc.size()).strip_edges();
		if (!line.is_empty()) {
			MutexLock lock(bridge->queue_mutex);
			bridge->inbox.push_back(line);
		}
	}
	memfree(buf);
	bridge->stdin_closed.set();
}

void MCPStdioBridge::_worker_func(void *p_userdata) {
	Worker *w = static_cast<Worker *>(p_userdata);
	w->bridge->_handle_line(w->line);
	w->done.set();
}

bool MCPStdioBridge::_discover_target(Target &r_target, String &r_error) {
	const String env_url = OS::get_singleton()->get_environment("GODOT_MCP_URL");
	if (!env_url.is_empty()) {
		Target t;
		if (!parse_url(env_url, t.host, t.port, t.path)) {
			r_error = "GODOT_MCP_URL must be an http:// URL, such as http://127.0.0.1:6570/mcp.";
			return false;
		}
		t.token = OS::get_singleton()->get_environment("GODOT_MCP_TOKEN");
		if (t.token.is_empty()) {
			r_error = "GODOT_MCP_URL is set but GODOT_MCP_TOKEN is empty.";
			return false;
		}
		t.description = env_url.strip_edges() + " (from GODOT_MCP_URL)";
		r_target = t;
		return true;
	}

	String project;
	if (ProjectSettings::get_singleton()) {
		project = ProjectSettings::get_singleton()->get_resource_path();
	}
	const Dictionary inst = AIInstanceRegistry::find_best_instance(project);
	if (inst.is_empty()) {
		r_error = get_no_editor_message();
		return false;
	}
	Target t;
	const String url = inst.get("url", "");
	if (!parse_url(url, t.host, t.port, t.path)) {
		r_error = "The editor instance file has an invalid URL.";
		return false;
	}
	t.token = inst.get("token", "");
	t.description = url + " (project \"" + String(inst.get("projectName", "")) + "\", pid " + itos(int64_t(inst.get("pid", 0))) + ")";
	r_target = t;
	return true;
}

MCPStdioBridge::PostResult MCPStdioBridge::_post(const Target &p_target, const String &p_body, const String &p_session, const String &p_version) {
	PostResult res;
	Ref<HTTPClient> client = Ref<HTTPClient>(HTTPClient::create());
	if (client.is_null()) {
		res.error = ERR_UNAVAILABLE;
		return res;
	}
	client->set_blocking_mode(false);
	Error err = client->connect_to_host(p_target.host, p_target.port);
	if (err != OK) {
		res.error = err;
		return res;
	}
	const uint64_t start = OS::get_singleton()->get_ticks_usec();
	while (client->get_status() == HTTPClient::STATUS_RESOLVING || client->get_status() == HTTPClient::STATUS_CONNECTING) {
		client->poll();
		if (exiting.is_set() || OS::get_singleton()->get_ticks_usec() - start > MCP_BRIDGE_CONNECT_TIMEOUT_USEC) {
			res.error = ERR_TIMEOUT;
			return res;
		}
		OS::get_singleton()->delay_usec(1000);
	}
	if (client->get_status() != HTTPClient::STATUS_CONNECTED) {
		res.error = ERR_CANT_CONNECT;
		return res;
	}

	Vector<String> headers;
	headers.push_back("Content-Type: application/json");
	headers.push_back("Accept: application/json, text/event-stream");
	headers.push_back("Authorization: Bearer " + p_target.token);
	if (!p_session.is_empty()) {
		headers.push_back(String(MCP_HEADER_SESSION_ID) + ": " + p_session);
	}
	if (!p_version.is_empty()) {
		headers.push_back(String(MCP_HEADER_PROTOCOL_VERSION) + ": " + p_version);
	}
	const CharString body = p_body.utf8();
	err = client->request(HTTPClient::METHOD_POST, p_target.path, headers, (const uint8_t *)body.get_data(), body.length());
	if (err != OK) {
		res.error = err;
		return res;
	}
	while (client->get_status() == HTTPClient::STATUS_REQUESTING) {
		client->poll();
		if (exiting.is_set()) {
			res.error = ERR_SKIP;
			return res;
		}
		OS::get_singleton()->delay_usec(1000);
	}
	if (!client->has_response()) {
		res.error = ERR_CONNECTION_ERROR;
		return res;
	}

	res.status = client->get_response_code();
	List<String> response_headers;
	client->get_response_headers(&response_headers);
	String content_type;
	for (const String &h : response_headers) {
		const int colon = h.find_char(':');
		if (colon <= 0) {
			continue;
		}
		const String name = h.substr(0, colon).strip_edges().to_lower();
		const String value = h.substr(colon + 1).strip_edges();
		if (name == "content-type") {
			content_type = value.to_lower();
		} else if (name == "mcp-session-id") {
			res.session_id = value;
		}
	}
	const bool sse = content_type.begins_with("text/event-stream");

	SSEParser parser;
	Vector<uint8_t> raw;
	while (client->get_status() == HTTPClient::STATUS_BODY) {
		client->poll();
		const PackedByteArray chunk = client->read_response_body_chunk();
		if (chunk.is_empty()) {
			if (exiting.is_set()) {
				res.error = ERR_SKIP;
				return res;
			}
			OS::get_singleton()->delay_usec(1000);
			continue;
		}
		if (sse) {
			parser.feed(chunk.ptr(), chunk.size());
			while (parser.has_event()) {
				const SSEEvent ev = parser.pop_event();
				if (!ev.data.strip_edges().is_empty()) {
					res.messages.push_back(ev.data.strip_edges());
				}
			}
		} else if (raw.size() < MCP_BRIDGE_MAX_LINE) {
			raw.append_array(chunk);
		}
	}

	if (sse) {
		parser.finish();
		while (parser.has_event()) {
			const SSEEvent ev = parser.pop_event();
			if (!ev.data.strip_edges().is_empty()) {
				res.messages.push_back(ev.data.strip_edges());
			}
		}
		return res;
	}

	if (!raw.is_empty()) {
		res.body.append_utf8((const char *)raw.ptr(), raw.size());
	}
	const String text = res.body.strip_edges();
	if (!text.is_empty() && content_type.contains("json")) {
		if (!text.contains_char('\n') && !text.begins_with("[")) {
			res.messages.push_back(text);
		} else {
			const Variant parsed = JSON::parse_string(text);
			if (parsed.get_type() == Variant::ARRAY) {
				const Array arr = parsed;
				for (const Variant &v : arr) {
					res.messages.push_back(JSON::stringify(v));
				}
			} else if (parsed.get_type() == Variant::DICTIONARY) {
				res.messages.push_back(JSON::stringify(parsed));
			}
		}
	}
	return res;
}

bool MCPStdioBridge::_reconnect(uint64_t p_seen_generation, bool p_rediscover, bool p_reinitialize) {
	MutexLock reconnect_lock(reconnect_mutex);
	{
		MutexLock lock(state_mutex);
		if (generation != p_seen_generation) {
			return true; // Another worker already reconnected.
		}
	}
	Target t;
	if (p_rediscover) {
		String error;
		if (!_discover_target(t, error)) {
			return false;
		}
		_log("forwarding to " + t.description);
		MutexLock lock(state_mutex);
		target = t;
		has_target = true;
	} else {
		MutexLock lock(state_mutex);
		t = target;
	}

	String init_line;
	{
		MutexLock lock(state_mutex);
		init_line = initialize_line;
		if (!p_reinitialize || init_line.is_empty()) {
			session_id = String();
			generation++;
			return true;
		}
	}

	// Replay the client's initialize to get a new session, then tell the server initialization is done.
	const PostResult init = _post(t, init_line, String(), String());
	if (init.error != OK || init.status != 200 || init.session_id.is_empty()) {
		return false;
	}
	String version;
	if (!init.messages.is_empty()) {
		const Variant parsed = JSON::parse_string(init.messages[0]);
		if (parsed.get_type() == Variant::DICTIONARY) {
			const Dictionary result = Dictionary(parsed).get("result", Dictionary());
			version = result.get("protocolVersion", "");
		}
	}
	{
		MutexLock lock(state_mutex);
		session_id = init.session_id;
		protocol_version = version;
		generation++;
	}
	_post(t, JSON::stringify(MCPJsonRpc::make_notification("notifications/initialized")), init.session_id, version);
	return true;
}

void MCPStdioBridge::_handle_line(const String &p_line) {
	Ref<JSON> json;
	json.instantiate();
	if (json->parse(p_line) != OK) {
		_write_error(Variant(), MCP_PARSE_ERROR, "Parse error: " + json->get_error_message());
		return;
	}
	if (json->get_data().get_type() != Variant::DICTIONARY) {
		_write_error(Variant(), MCP_INVALID_REQUEST, "Expected one JSON-RPC object per line.");
		return;
	}
	const Dictionary msg = json->get_data();
	const bool has_id = msg.has("id") && MCPProtocol::is_valid_id(msg["id"]);
	const Variant id = has_id ? MCPProtocol::normalize_id(msg["id"]) : Variant();
	const String method = msg.get("method", "");
	const bool is_request = has_id && !method.is_empty();
	const bool is_initialize = method == "initialize";

	Target t;
	bool found = false;
	{
		MutexLock lock(state_mutex);
		if (is_initialize) {
			initialize_line = p_line;
		}
		found = has_target;
		t = target;
	}
	if (!found) {
		MutexLock reconnect_lock(reconnect_mutex);
		{
			MutexLock lock(state_mutex);
			found = has_target;
			t = target;
		}
		if (!found) {
			String error;
			if (!_discover_target(t, error)) {
				_log(error);
				if (is_request) {
					_write_error(id, MCP_INTERNAL_ERROR, error);
				}
				return;
			}
			_log("forwarding to " + t.description);
			MutexLock lock(state_mutex);
			target = t;
			has_target = true;
		}
	}

	PostResult res;
	for (int attempt = 0; attempt < 2; attempt++) {
		String session;
		String version;
		uint64_t gen = 0;
		{
			MutexLock lock(state_mutex);
			t = target;
			gen = generation;
			if (!is_initialize) {
				session = session_id;
				version = protocol_version;
			}
		}
		res = _post(t, p_line, session, version);
		if (exiting.is_set()) {
			return;
		}
		const bool last = attempt == 1;
		if (res.error != OK) {
			// The editor may have restarted on another port: look again.
			if (!last && _reconnect(gen, true, !is_initialize && !session.is_empty())) {
				continue;
			}
			break;
		}
		if (!last && res.status == 401 && OS::get_singleton()->get_environment("GODOT_MCP_URL").is_empty()) {
			// Token rotated: re-read the instance file.
			if (_reconnect(gen, true, !is_initialize && !session.is_empty())) {
				continue;
			}
		}
		if (!last && res.status == 404 && !is_initialize && !session.is_empty()) {
			// The session ended (editor restarted the server): start a new one transparently.
			if (_reconnect(gen, false, true)) {
				continue;
			}
		}
		break;
	}

	if (res.error != OK) {
		if (is_request) {
			_write_error(id, MCP_INTERNAL_ERROR, "Can't reach the Godot editor MCP server (" + String(error_names[res.error]) + "). " + get_no_editor_message());
		}
		return;
	}

	if (is_initialize && res.status == 200 && !res.session_id.is_empty()) {
		String version;
		if (!res.messages.is_empty()) {
			const Variant parsed = JSON::parse_string(res.messages[0]);
			if (parsed.get_type() == Variant::DICTIONARY) {
				const Dictionary result = Dictionary(parsed).get("result", Dictionary());
				version = result.get("protocolVersion", "");
			}
		}
		MutexLock lock(state_mutex);
		session_id = res.session_id;
		protocol_version = version;
		generation++;
	}

	if (res.status >= 200 && res.status < 300) {
		for (const String &m : res.messages) {
			_write_line(m);
		}
		return;
	}

	if (is_request) {
		String detail = res.body.strip_edges();
		const Variant parsed = JSON::parse_string(detail);
		if (parsed.get_type() == Variant::DICTIONARY && Dictionary(parsed).has("error")) {
			const Dictionary err = Dictionary(parsed)["error"];
			detail = err.get("message", detail);
		}
		if (detail.length() > 500) {
			detail = detail.substr(0, 500) + "...";
		}
		_write_error(id, MCP_INTERNAL_ERROR, "The Godot editor MCP server answered HTTP " + itos(res.status) + ": " + detail);
	}
}

void MCPStdioBridge::initialize() {
	MainLoop::initialize();
	quit = false;
	reader_thread.start(_reader_func, this);
}

bool MCPStdioBridge::process(double p_time) {
	MainLoop::process(p_time);

	for (List<Worker *>::Element *E = workers.front(); E;) {
		List<Worker *>::Element *next = E->next();
		Worker *w = E->get();
		if (w->done.is_set()) {
			w->thread.wait_to_finish();
			memdelete(w);
			workers.erase(E);
		}
		E = next;
	}

	while (workers.size() < MAX_WORKERS) {
		String line;
		{
			MutexLock lock(queue_mutex);
			if (inbox.is_empty()) {
				break;
			}
			line = inbox.front()->get();
			inbox.pop_front();
		}
		Worker *w = memnew(Worker);
		w->line = line;
		w->bridge = this;
		workers.push_back(w);
		w->thread.start(_worker_func, w);
	}

	if (stdin_closed.is_set() && workers.is_empty()) {
		MutexLock lock(queue_mutex);
		quit = inbox.is_empty();
	}
	return quit;
}

void MCPStdioBridge::finalize() {
	exiting.set();
	for (Worker *w : workers) {
		w->thread.wait_to_finish();
		memdelete(w);
	}
	workers.clear();
	if (stdin_closed.is_set() && reader_thread.is_started()) {
		reader_thread.wait_to_finish();
	}
	MainLoop::finalize();
}
