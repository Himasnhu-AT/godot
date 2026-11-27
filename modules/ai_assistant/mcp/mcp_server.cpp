/**************************************************************************/
/*  mcp_server.cpp                                                        */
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

#include "mcp_server.h"

#include "../core/ai_settings.h"
#include "../core/ai_tool_registry.h"
#include "../net/http_server_lite.h"
#include "mcp_protocol.h"
#include "mcp_types.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "core/templates/hash_set.h"

#ifdef TOOLS_ENABLED
#include "editor/settings/editor_settings.h"
#endif

MCPServer *MCPServer::singleton = nullptr;
int MCPServer::port_override = -1;

static constexpr uint64_t MCP_KEEPALIVE_INTERVAL_USEC = 15 * 1000000ULL;
static constexpr uint64_t MCP_TOOLS_CHECK_INTERVAL_USEC = 1000000ULL;

void MCPServer::_bind_methods() {
	// Not registered with ClassDB (no docs); bound so the editor UI can use has_method()/call().
	ClassDB::bind_method(D_METHOD("get_connection_info"), &MCPServer::get_connection_info);
	ClassDB::bind_method(D_METHOD("get_url"), &MCPServer::get_url);
	ClassDB::bind_method(D_METHOD("get_token"), &MCPServer::get_token);
	ClassDB::bind_method(D_METHOD("get_port"), &MCPServer::get_port);
	ClassDB::bind_method(D_METHOD("is_running"), &MCPServer::is_running);
	ClassDB::bind_method(D_METHOD("rotate_token"), &MCPServer::rotate_token);
}

bool MCPServer::constant_time_equals(const String &p_a, const String &p_b) {
	const CharString a = p_a.utf8();
	const CharString b = p_b.utf8();
	const int la = a.length();
	const int lb = b.length();
	uint32_t diff = (uint32_t)(la ^ lb);
	const int n = MAX(la, lb);
	for (int i = 0; i < n; i++) {
		const uint8_t ca = la > 0 ? (uint8_t)a[i % la] : 0;
		const uint8_t cb = lb > 0 ? (uint8_t)b[i % lb] : 0;
		diff |= (uint32_t)(ca ^ cb);
	}
	return diff == 0 && la > 0;
}

static String _strip_trailing_slash(const String &p_s) {
	String s = p_s.strip_edges();
	while (s.ends_with("/")) {
		s = s.substr(0, s.length() - 1);
	}
	return s;
}

bool MCPServer::is_origin_allowed(const String &p_origin, const String &p_allowed) {
	const String origin = _strip_trailing_slash(p_origin).to_lower();
	if (origin.is_empty()) {
		return false;
	}
	for (const String &entry : p_allowed.split(",", false)) {
		const String e = _strip_trailing_slash(entry).to_lower();
		if (!e.is_empty() && e == origin) {
			return true;
		}
	}
	String rest;
	if (origin.begins_with("http://")) {
		rest = origin.substr(7);
	} else if (origin.begins_with("https://")) {
		rest = origin.substr(8);
	} else {
		return false;
	}
	if (rest.contains_char('/') || rest.contains_char('@')) {
		return false;
	}
	String host = rest;
	String port_str;
	if (rest.begins_with("[")) {
		const int close = rest.find_char(']');
		if (close < 0) {
			return false;
		}
		host = rest.substr(0, close + 1);
		const String tail = rest.substr(close + 1);
		if (!tail.is_empty()) {
			if (!tail.begins_with(":")) {
				return false;
			}
			port_str = tail.substr(1);
		}
	} else {
		const int colon = rest.rfind_char(':');
		if (colon >= 0) {
			host = rest.substr(0, colon);
			port_str = rest.substr(colon + 1);
		}
	}
	if (!port_str.is_empty()) {
		if (!port_str.is_valid_int() || port_str.begins_with("-") || port_str.begins_with("+") || port_str.to_int() > 65535) {
			return false;
		}
	}
	return host == "localhost" || host == "127.0.0.1" || host == "[::1]";
}

String MCPServer::_shell_quote(const String &p_arg) {
	bool plain = !p_arg.is_empty();
	for (int i = 0; i < p_arg.length() && plain; i++) {
		const char32_t c = p_arg[i];
		plain = is_ascii_alphanumeric_char(c) || c == '/' || c == '.' || c == '_' || c == '-' || c == ':' || c == '\\';
	}
	if (plain) {
		return p_arg;
	}
#ifdef WINDOWS_ENABLED
	return "\"" + p_arg.replace("\"", "\\\"") + "\"";
#else
	return "'" + p_arg.replace("'", "'\\''") + "'";
#endif
}

uint32_t MCPServer::_compute_tools_hash() {
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	if (!registry) {
		return 0;
	}
	uint32_t h = hash_murmur3_one_32(0);
	for (const Ref<AITool> &tool : registry->list_tools(false)) {
		h = hash_murmur3_one_32(tool->get_name().hash(), h);
		h = hash_murmur3_one_32(tool->get_description().hash(), h);
	}
	return hash_fmix32(h);
}

String MCPServer::_get_allowed_origins() const {
	if (has_allowed_origins_override) {
		return allowed_origins_override;
	}
#ifdef TOOLS_ENABLED
	return ai_get_setting(AI_SETTING_MCP_SERVER_ALLOWED_ORIGINS, String());
#else
	return String();
#endif
}

void MCPServer::set_allowed_origins(const String &p_allowed) {
	allowed_origins_override = p_allowed;
	has_allowed_origins_override = true;
}

bool MCPServer::_check_host(const HTTPLiteRequest &p_request) const {
	const String host = p_request.get_header("host").strip_edges().to_lower();
	const String port_suffix = ":" + itos(port);
	return host == "127.0.0.1" + port_suffix || host == "localhost" + port_suffix;
}

bool MCPServer::_check_auth(const HTTPLiteRequest &p_request) const {
	const String auth = p_request.get_header("authorization").strip_edges();
	if (auth.length() < 7 || auth.substr(0, 7).to_lower() != "bearer ") {
		return false;
	}
	return constant_time_equals(auth.substr(7).strip_edges(), token);
}

Vector<String> MCPServer::_cors_headers(const String &p_origin) const {
	Vector<String> h;
	if (!p_origin.is_empty()) {
		h.push_back("Access-Control-Allow-Origin: " + p_origin);
		h.push_back("Access-Control-Expose-Headers: Mcp-Session-Id, MCP-Protocol-Version");
		h.push_back("Vary: Origin");
	}
	return h;
}

void MCPServer::_send_json(int p_connection_id, int p_status, const Dictionary &p_body, const Vector<String> &p_headers) {
	Vector<String> headers = p_headers;
	headers.push_back("Content-Type: application/json");
	headers.push_back("Cache-Control: no-store");
	http->send_response(p_connection_id, p_status, headers, p_body.is_empty() ? String() : JSON::stringify(p_body));
}

void MCPServer::_send_empty(int p_connection_id, int p_status, const Vector<String> &p_headers) {
	http->send_response(p_connection_id, p_status, p_headers, String());
}

void MCPServer::_handle_request(const HTTPLiteRequest &p_request) {
	const int conn = p_request.connection_id;
	const String origin = p_request.get_header("origin");

	// DNS rebinding protection: the Host must be this server, and a browser Origin must be local or allowlisted.
	if (!_check_host(p_request)) {
		_send_json(conn, 403, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Forbidden: invalid Host header."), Vector<String>());
		return;
	}
	if (!origin.is_empty() && !is_origin_allowed(origin, _get_allowed_origins())) {
		_send_json(conn, 403, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Forbidden: origin not allowed."), Vector<String>());
		return;
	}
	const Vector<String> cors = _cors_headers(origin);

	if (p_request.method == "OPTIONS") {
		Vector<String> h = cors;
		h.push_back("Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS");
		h.push_back("Access-Control-Allow-Headers: Authorization, Content-Type, Accept, Mcp-Session-Id, MCP-Protocol-Version, Last-Event-ID");
		h.push_back("Access-Control-Max-Age: 600");
		_send_empty(conn, 204, h);
		return;
	}

	if (!_check_auth(p_request)) {
		Vector<String> h = cors;
		h.push_back("WWW-Authenticate: Bearer realm=\"godot-mcp\"");
		_send_json(conn, 401, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Unauthorized: send \"Authorization: Bearer <token>\" (see the editor's AI Assistant dock)."), h);
		return;
	}

	if (p_request.path != MCP_ENDPOINT_PATH) {
		_send_json(conn, 404, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Not found. The MCP endpoint is " MCP_ENDPOINT_PATH "."), cors);
		return;
	}

	if (p_request.method == "POST") {
		_handle_post(p_request, cors);
	} else if (p_request.method == "GET") {
		_handle_get(p_request, cors);
	} else if (p_request.method == "DELETE") {
		_handle_delete(p_request, cors);
	} else {
		Vector<String> h = cors;
		h.push_back("Allow: GET, POST, DELETE, OPTIONS");
		_send_json(conn, 405, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Method not allowed."), h);
	}
}

void MCPServer::_handle_post(const HTTPLiteRequest &p_request, const Vector<String> &p_cors) {
	const int conn = p_request.connection_id;
	const String content_type = p_request.get_header("content-type").to_lower();
	if (!content_type.is_empty() && !content_type.contains("json")) {
		_send_json(conn, 415, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Content-Type must be application/json."), p_cors);
		return;
	}

	const MCPProtocol::Result r = protocol->handle_json(p_request.get_body_string(), p_request.get_header("mcp-session-id").strip_edges(), p_request.get_header("mcp-protocol-version").strip_edges());
	switch (r.kind) {
		case MCPProtocol::RESULT_RESPONSE: {
			Vector<String> h = p_cors;
			if (!r.session_id.is_empty()) {
				h.push_back(String(MCP_HEADER_SESSION_ID) + ": " + r.session_id);
			}
			_send_json(conn, 200, r.response, h);
		} break;
		case MCPProtocol::RESULT_ACCEPTED: {
			_send_empty(conn, 202, p_cors);
		} break;
		case MCPProtocol::RESULT_HTTP_ERROR: {
			_send_json(conn, r.http_status, r.response, p_cors);
		} break;
		case MCPProtocol::RESULT_PENDING: {
			PendingResponse pr;
			pr.connection_id = conn;
			pr.origin = p_request.get_header("origin");
			pr.sse = p_request.get_header("accept").to_lower().contains("text/event-stream");
			if (pr.sse) {
				Vector<String> h = p_cors;
				h.push_back("Content-Type: text/event-stream");
				h.push_back("Cache-Control: no-cache");
				http->begin_stream(conn, 200, h);
			}
			pending_responses.insert(r.op_id, pr);
		} break;
	}
}

void MCPServer::_handle_get(const HTTPLiteRequest &p_request, const Vector<String> &p_cors) {
	const int conn = p_request.connection_id;
	if (!p_request.get_header("accept").to_lower().contains("text/event-stream")) {
		_send_json(conn, 406, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "GET needs Accept: text/event-stream."), p_cors);
		return;
	}
	const String session = p_request.get_header("mcp-session-id").strip_edges();
	if (session.is_empty()) {
		_send_json(conn, 400, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Missing Mcp-Session-Id header."), p_cors);
		return;
	}
	if (!protocol->has_session(session)) {
		_send_json(conn, 404, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Unknown or expired session."), p_cors);
		return;
	}
	const String version = p_request.get_header("mcp-protocol-version").strip_edges();
	if (!version.is_empty() && !MCPProtocol::is_supported_version(version)) {
		_send_json(conn, 400, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Unsupported MCP-Protocol-Version."), p_cors);
		return;
	}
	Vector<String> h = p_cors;
	h.push_back("Content-Type: text/event-stream");
	h.push_back("Cache-Control: no-cache");
	if (http->begin_stream(conn, 200, h) == OK) {
		notification_streams.insert(conn, session);
	}
}

void MCPServer::_handle_delete(const HTTPLiteRequest &p_request, const Vector<String> &p_cors) {
	const int conn = p_request.connection_id;
	const String session = p_request.get_header("mcp-session-id").strip_edges();
	if (session.is_empty()) {
		_send_json(conn, 400, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Missing Mcp-Session-Id header."), p_cors);
		return;
	}
	if (!protocol->end_session(session)) {
		_send_json(conn, 404, MCPJsonRpc::make_error(Variant(), MCP_INVALID_REQUEST, "Unknown or expired session."), p_cors);
		return;
	}
	Vector<int> ended;
	for (const KeyValue<int, String> &E : notification_streams) {
		if (E.value == session) {
			ended.push_back(E.key);
		}
	}
	for (int id : ended) {
		http->end_stream(id);
		notification_streams.erase(id);
	}
	_send_empty(conn, 200, p_cors);
}

void MCPServer::_deliver_completed() {
	while (protocol->has_completed()) {
		const MCPProtocol::Completed c = protocol->pop_completed();
		const PendingResponse *pr = pending_responses.getptr(c.op_id);
		if (!pr) {
			continue;
		}
		const PendingResponse p = *pr;
		pending_responses.erase(c.op_id);
		if (!http->is_connection_open(p.connection_id)) {
			continue; // The client disconnected; the result is dropped.
		}
		if (p.sse) {
			http->stream_write(p.connection_id, "event: message\ndata: " + JSON::stringify(c.response) + "\n\n");
			http->end_stream(p.connection_id);
		} else {
			_send_json(p.connection_id, 200, c.response, _cors_headers(p.origin));
		}
	}
}

void MCPServer::_send_notifications() {
	const uint64_t now = OS::get_singleton()->get_ticks_usec();

	if (now - last_tools_check_usec >= MCP_TOOLS_CHECK_INTERVAL_USEC) {
		last_tools_check_usec = now;
		const uint32_t h = _compute_tools_hash();
		if (h != tools_hash) {
			tools_hash = h;
			// One stream per session: a message must not be broadcast on several streams of the same session.
			const String message = "event: message\ndata: " + JSON::stringify(MCPJsonRpc::make_notification("notifications/tools/list_changed")) + "\n\n";
			HashSet<String> notified;
			for (const KeyValue<int, String> &E : notification_streams) {
				if (notified.has(E.value) || !protocol->has_session(E.value)) {
					continue;
				}
				if (http->stream_write(E.key, message) == OK) {
					notified.insert(E.value);
				}
			}
		}
	}

	if (now - last_keepalive_usec >= MCP_KEEPALIVE_INTERVAL_USEC) {
		last_keepalive_usec = now;
		for (const KeyValue<int, String> &E : notification_streams) {
			http->stream_write(E.key, ": keepalive\n\n");
		}
		for (const KeyValue<uint64_t, PendingResponse> &E : pending_responses) {
			if (E.value.sse) {
				http->stream_write(E.value.connection_id, ": keepalive\n\n");
			}
		}
	}
}

Error MCPServer::start(int p_port) {
	ERR_FAIL_COND_V_MSG(running, ERR_ALREADY_IN_USE, "The MCP server is already running.");
	ERR_FAIL_COND_V(p_port < 0 || p_port > 65535, ERR_INVALID_PARAMETER);

	const Error err = http->listen(p_port);
	if (err != OK) {
		return err;
	}
	port = http->get_port();
	token = _load_or_create_token();
	if (token.is_empty()) {
		http->stop();
		return ERR_CANT_CREATE;
	}
	running = true;
	tools_hash = _compute_tools_hash();
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	last_tools_check_usec = now;
	last_keepalive_usec = now;
	last_heartbeat_usec = now;
	if (instance_registry.register_self(port, token, get_url()) != OK) {
		WARN_PRINT("MCP server: can't write the instance file; \"--mcp-stdio\" will not find this editor.");
	}
	return OK;
}

void MCPServer::stop() {
	if (!running) {
		return;
	}
	running = false;
	http->stop();
	protocol->clear();
	pending_responses.clear();
	notification_streams.clear();
	instance_registry.unregister_self();
	port = 0;
	token = String();
}

void MCPServer::poll(uint64_t p_budget_usec) {
	if (!running) {
		return;
	}
	http->poll(p_budget_usec);
	while (http->has_request()) {
		_handle_request(http->pop_request());
	}
	_deliver_completed();
	for (int id : http->take_closed_connections()) {
		notification_streams.erase(id);
	}
	_send_notifications();

	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	if (now - last_heartbeat_usec >= AIInstanceRegistry::HEARTBEAT_INTERVAL_USEC) {
		last_heartbeat_usec = now;
		instance_registry.refresh_heartbeat();
	}
}

String MCPServer::get_url() const {
	return "http://127.0.0.1:" + itos(port) + MCP_ENDPOINT_PATH;
}

// The token is kept in the user's data dir (owner-only), so clients configured with
// `claude mcp add --transport http ... --header "Authorization: Bearer <token>"` keep working after an
// editor restart. rotate_token() replaces it.
static String _token_path() {
	return ai_get_data_dir().path_join("mcp_server_token");
}

static bool _is_valid_token(const String &p_token) {
	if (p_token.length() != 64) {
		return false;
	}
	for (int i = 0; i < p_token.length(); i++) {
		if (!is_hex_digit(p_token[i])) {
			return false;
		}
	}
	return true;
}

static Error _save_token(const String &p_token) {
	const String path = _token_path();
	const BitField<FileAccess::UnixPermissionFlags> owner_rw = FileAccess::UNIX_READ_OWNER | FileAccess::UNIX_WRITE_OWNER;
	// FileAccess writes to a temporary file that takes the permissions of the existing file, so make the file
	// owner-only while it is still empty: the token is never on disk with wider permissions.
	if (!FileAccess::exists(path)) {
		Ref<FileAccess> empty = FileAccess::open(path, FileAccess::WRITE);
		ERR_FAIL_COND_V_MSG(empty.is_null(), ERR_CANT_CREATE, "MCP server: can't save the access token.");
	}
	FileAccess::set_unix_permissions(path, owner_rw);
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
	ERR_FAIL_COND_V_MSG(f.is_null(), ERR_CANT_CREATE, "MCP server: can't save the access token.");
	f->store_string(p_token);
	f.unref();
	FileAccess::set_unix_permissions(path, owner_rw);
	return OK;
}

String MCPServer::_load_or_create_token() {
	const String path = _token_path();
	if (FileAccess::exists(path)) {
		const String saved = FileAccess::get_file_as_string(path).strip_edges();
		if (_is_valid_token(saved)) {
			return saved;
		}
	}
	const String fresh = MCPProtocol::generate_random_hex(32);
	if (!fresh.is_empty()) {
		_save_token(fresh);
	}
	return fresh;
}

void MCPServer::rotate_token() {
	const String new_token = MCPProtocol::generate_random_hex(32);
	ERR_FAIL_COND(new_token.is_empty());
	_save_token(new_token);
	token = new_token;
	if (running) {
		instance_registry.register_self(port, token, get_url());
	}
}

Dictionary MCPServer::get_connection_info() const {
	Dictionary info;
	const String url = get_url();
	info["url"] = url;
	info["token"] = token;
	String project;
	if (ProjectSettings::get_singleton()) {
		project = AIInstanceRegistry::normalize_project_path(ProjectSettings::get_singleton()->get_resource_path());
	}
	const String exe = OS::get_singleton()->get_executable_path();
	const String stdio = _shell_quote(exe) + " --mcp-stdio --path " + _shell_quote(project);
	info["stdio_command"] = stdio;
	info["claude_code_command"] = "claude mcp add --transport http godot " + url + " --header \"Authorization: Bearer " + token + "\"";
	info["claude_code_stdio_command"] = "claude mcp add godot -- " + stdio;
	return info;
}

int MCPServer::get_connection_count() const {
	return http->get_connection_count();
}

MCPServer::MCPServer() {
	singleton = this;
	http = memnew(HTTPServerLite);
	protocol = memnew(MCPProtocol);
}

MCPServer::~MCPServer() {
	stop();
	memdelete(protocol);
	memdelete(http);
	if (singleton == this) {
		singleton = nullptr;
	}
}
