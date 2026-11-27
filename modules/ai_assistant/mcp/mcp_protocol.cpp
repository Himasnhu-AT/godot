/**************************************************************************/
/*  mcp_protocol.cpp                                                      */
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

#include "mcp_protocol.h"

#include "../core/ai_ops_executor.h"
#include "../core/ai_tool_registry.h"

#include "core/crypto/crypto_core.h"
#include "core/io/json.h"
#include "core/math/math_funcs.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/version.h"

static const char *MCP_SERVER_INSTRUCTIONS =
		"You are connected to a running Godot editor. Tools act on the project open in this editor.\n"
		"- Node paths are relative to the root of the currently edited scene (\".\" is the root).\n"
		"- Scene edits go through the editor's undo/redo history (named \"AI: ...\"), so the user can undo them.\n"
		"- Some tools (file writes, running the game, destructive operations) need the user's approval in the editor; "
		"such calls wait for the user and may be declined.\n"
		"- Prefer reading the scene tree before editing, and save scenes explicitly when asked.";

bool MCPProtocol::is_supported_version(const String &p_version) {
	for (const char *v : MCP_PROTOCOL_VERSIONS) {
		if (p_version == v) {
			return true;
		}
	}
	return false;
}

String MCPProtocol::negotiate_version(const String &p_client_version) {
	return is_supported_version(p_client_version) ? p_client_version : String(MCP_LATEST_PROTOCOL_VERSION);
}

String MCPProtocol::generate_random_hex(int p_bytes) {
	ERR_FAIL_COND_V(p_bytes <= 0 || p_bytes > 256, String());
	Vector<uint8_t> buf;
	buf.resize(p_bytes);
	const Error err = CryptoCore::generate_random(buf.ptrw(), p_bytes);
	ERR_FAIL_COND_V_MSG(err != OK, String(), "Can't generate random bytes.");
	return String::hex_encode_buffer(buf.ptr(), p_bytes);
}

Variant MCPProtocol::normalize_id(const Variant &p_id) {
	if (p_id.get_type() == Variant::FLOAT) {
		const double d = p_id;
		if (Math::is_finite(d) && d == Math::floor(d) && Math::abs(d) < 9007199254740992.0) {
			return (int64_t)d;
		}
	}
	return p_id;
}

bool MCPProtocol::is_valid_id(const Variant &p_id) {
	const Variant::Type t = p_id.get_type();
	return t == Variant::STRING || t == Variant::INT || t == Variant::FLOAT;
}

MCPProtocol::Result MCPProtocol::_http_error(int p_status, int p_code, const String &p_message, const Variant &p_id) {
	Result r;
	r.kind = RESULT_HTTP_ERROR;
	r.http_status = p_status;
	r.response = MCPJsonRpc::make_error(p_id, p_code, p_message);
	return r;
}

MCPProtocol::Result MCPProtocol::_response(const Dictionary &p_message) {
	Result r;
	r.kind = RESULT_RESPONSE;
	r.http_status = 200;
	r.response = p_message;
	return r;
}

MCPProtocol::Result MCPProtocol::handle_json(const String &p_json, const String &p_session_id, const String &p_protocol_version) {
	Ref<JSON> json;
	json.instantiate();
	if (json->parse(p_json) != OK) {
		return _http_error(400, MCP_PARSE_ERROR, "Parse error: " + json->get_error_message());
	}
	return handle_message(json->get_data(), p_session_id, p_protocol_version);
}

MCPProtocol::Result MCPProtocol::handle_message(const Variant &p_message, const String &p_session_id, const String &p_protocol_version) {
	if (p_message.get_type() == Variant::ARRAY) {
		return _http_error(400, MCP_INVALID_REQUEST, "JSON-RPC batches are not supported; send one message per request.");
	}
	if (p_message.get_type() != Variant::DICTIONARY) {
		return _http_error(400, MCP_INVALID_REQUEST, "Invalid request: expected a JSON-RPC object.");
	}
	const Dictionary msg = p_message;
	const bool has_id = msg.has("id") && is_valid_id(msg["id"]);
	const Variant id = has_id ? normalize_id(msg["id"]) : Variant();
	if (String(msg.get("jsonrpc", "")) != "2.0") {
		return _http_error(400, MCP_INVALID_REQUEST, "Invalid request: \"jsonrpc\" must be \"2.0\".", id);
	}
	const bool has_method = msg.has("method") && msg["method"].get_type() == Variant::STRING;
	const Variant params_v = msg.get("params", Variant());
	if (params_v.get_type() != Variant::NIL && params_v.get_type() != Variant::DICTIONARY) {
		if (has_method && has_id) {
			return _response(MCPJsonRpc::make_error(id, MCP_INVALID_PARAMS, "Invalid params: expected an object."));
		}
		return _http_error(400, MCP_INVALID_PARAMS, "Invalid params: expected an object.", id);
	}
	const Dictionary params = params_v.get_type() == Variant::DICTIONARY ? Dictionary(params_v) : Dictionary();
	const String method = has_method ? String(msg["method"]) : String();

	if (method == "initialize") {
		if (!has_id) {
			return _http_error(400, MCP_INVALID_REQUEST, "initialize must be a request with an id.");
		}
		return _handle_initialize(id, params);
	}

	// Everything else belongs to a session.
	if (p_session_id.is_empty()) {
		return _http_error(400, MCP_INVALID_REQUEST, "Missing Mcp-Session-Id header. Send initialize first.");
	}
	Session *session = sessions.getptr(p_session_id);
	if (!session) {
		return _http_error(404, MCP_INVALID_REQUEST, "Unknown or expired session. Send a new initialize request.");
	}
	if (!p_protocol_version.is_empty() && !is_supported_version(p_protocol_version)) {
		return _http_error(400, MCP_INVALID_REQUEST, "Unsupported MCP-Protocol-Version: " + p_protocol_version + ".");
	}

	if (!has_method) {
		if (has_id && (msg.has("result") || msg.has("error"))) {
			Result r;
			r.kind = RESULT_ACCEPTED; // A response to a server request; this server sends none.
			r.http_status = 202;
			return r;
		}
		return _http_error(400, MCP_INVALID_REQUEST, "Invalid request: missing \"method\".", id);
	}

	if (!has_id) {
		// Notification.
		if (method == "notifications/initialized") {
			session->initialized = true;
		} else if (method == "notifications/cancelled") {
			if (params.has("requestId")) {
				_cancel_pending(p_session_id, normalize_id(params["requestId"]));
			}
		}
		Result r;
		r.kind = RESULT_ACCEPTED;
		r.http_status = 202;
		return r;
	}

	if (method == "ping") {
		return _response(MCPJsonRpc::make_result(id, Dictionary()));
	}
	if (method == "tools/list") {
		Dictionary result;
		AIToolRegistry *registry = AIToolRegistry::get_singleton();
		// Tools from remote MCP servers are not re-exported.
		result["tools"] = registry ? registry->to_mcp_tools(false) : Array();
		return _response(MCPJsonRpc::make_result(id, result));
	}
	if (method == "tools/call") {
		return _handle_tools_call(id, params, p_session_id);
	}
	return _response(MCPJsonRpc::make_error(id, MCP_METHOD_NOT_FOUND, "Method not found: " + method));
}

MCPProtocol::Result MCPProtocol::_handle_initialize(const Variant &p_id, const Dictionary &p_params) {
	if (sessions.size() >= MAX_SESSIONS) {
		_evict_oldest_session();
	}
	const String session_id = generate_random_hex(16);
	if (session_id.is_empty()) {
		return _response(MCPJsonRpc::make_error(p_id, MCP_INTERNAL_ERROR, "Can't create a session id."));
	}
	Session s;
	s.protocol_version = negotiate_version(p_params.get("protocolVersion", ""));
	s.client_info = p_params.get("clientInfo", Dictionary());
	s.created_usec = OS::get_singleton()->get_ticks_usec();
	sessions.insert(session_id, s);

	Dictionary tools_cap;
	tools_cap["listChanged"] = true;
	Dictionary capabilities;
	capabilities["tools"] = tools_cap;
	Dictionary server_info;
	server_info["name"] = MCP_SERVER_NAME;
	server_info["title"] = "Godot Editor";
	server_info["version"] = server_version;

	Dictionary result;
	result["protocolVersion"] = s.protocol_version;
	result["capabilities"] = capabilities;
	result["serverInfo"] = server_info;
	result["instructions"] = instructions;

	Result r = _response(MCPJsonRpc::make_result(p_id, result));
	r.session_id = session_id;
	return r;
}

MCPProtocol::Result MCPProtocol::_handle_tools_call(const Variant &p_id, const Dictionary &p_params, const String &p_session_id) {
	const Variant name_v = p_params.get("name", Variant());
	if (name_v.get_type() != Variant::STRING || String(name_v).is_empty()) {
		return _response(MCPJsonRpc::make_error(p_id, MCP_INVALID_PARAMS, "Invalid params: \"name\" must be a tool name."));
	}
	const String name = name_v;
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	if (name.begins_with(MCP_REMOTE_TOOL_PREFIX) || !registry || !registry->has_tool(name)) {
		return _response(MCPJsonRpc::make_error(p_id, MCP_INVALID_PARAMS, "Unknown tool: " + name));
	}
	const Variant args_v = p_params.get("arguments", Variant());
	if (args_v.get_type() != Variant::NIL && args_v.get_type() != Variant::DICTIONARY) {
		return _response(MCPJsonRpc::make_error(p_id, MCP_INVALID_PARAMS, "Invalid params: \"arguments\" must be an object."));
	}
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	if (!executor) {
		return _response(MCPJsonRpc::make_error(p_id, MCP_INTERNAL_ERROR, "The tool executor is not available."));
	}
	const Dictionary args = args_v.get_type() == Variant::DICTIONARY ? Dictionary(args_v) : Dictionary();
	const uint64_t op_id = executor->submit(name, args, "mcp:" + p_session_id, callable_mp(this, &MCPProtocol::_on_op_done));
	PendingCall pc;
	pc.request_id = p_id;
	pc.session_id = p_session_id;
	pending.insert(op_id, pc);

	Result r;
	r.kind = RESULT_PENDING;
	r.http_status = 200;
	r.op_id = op_id;
	return r;
}

void MCPProtocol::_on_op_done(uint64_t p_op_id, const Dictionary &p_result) {
	PendingCall *pc = pending.getptr(p_op_id);
	if (!pc) {
		return;
	}
	Completed c;
	c.op_id = p_op_id;
	c.session_id = pc->session_id;
	if (pc->cancelled) {
		c.response = MCPJsonRpc::make_error(pc->request_id, MCP_REQUEST_CANCELLED, "Request cancelled.");
	} else {
		c.response = MCPJsonRpc::make_result(pc->request_id, AIToolResult::from_dict(p_result).to_mcp());
	}
	pending.erase(p_op_id);
	completed.push_back(c);
}

void MCPProtocol::_cancel_pending(const String &p_session_id, const Variant &p_request_id) {
	for (KeyValue<uint64_t, PendingCall> &E : pending) {
		if (E.value.session_id == p_session_id && E.value.request_id == p_request_id) {
			E.value.cancelled = true;
			if (AIOpsExecutor::get_singleton()) {
				AIOpsExecutor::get_singleton()->cancel(E.key);
			}
		}
	}
}

void MCPProtocol::_evict_oldest_session() {
	String oldest;
	uint64_t oldest_usec = UINT64_MAX;
	for (const KeyValue<String, Session> &E : sessions) {
		if (E.value.created_usec < oldest_usec) {
			oldest_usec = E.value.created_usec;
			oldest = E.key;
		}
	}
	if (!oldest.is_empty()) {
		end_session(oldest);
	}
}

String MCPProtocol::get_session_protocol_version(const String &p_session_id) const {
	const Session *s = sessions.getptr(p_session_id);
	return s ? s->protocol_version : String();
}

bool MCPProtocol::end_session(const String &p_session_id) {
	if (!sessions.erase(p_session_id)) {
		return false;
	}
	if (AIOpsExecutor::get_singleton()) {
		AIOpsExecutor::get_singleton()->clear_session_grants("mcp:" + p_session_id);
	}
	for (KeyValue<uint64_t, PendingCall> &E : pending) {
		if (E.value.session_id == p_session_id && !E.value.cancelled) {
			E.value.cancelled = true;
			if (AIOpsExecutor::get_singleton()) {
				AIOpsExecutor::get_singleton()->cancel(E.key);
			}
		}
	}
	return true;
}

void MCPProtocol::clear() {
	for (const KeyValue<uint64_t, PendingCall> &E : pending) {
		if (AIOpsExecutor::get_singleton()) {
			AIOpsExecutor::get_singleton()->cancel(E.key);
		}
	}
	pending.clear();
	completed.clear();
	if (AIOpsExecutor::get_singleton()) {
		for (const KeyValue<String, Session> &E : sessions) {
			AIOpsExecutor::get_singleton()->clear_session_grants("mcp:" + E.key);
		}
	}
	sessions.clear();
}

MCPProtocol::Completed MCPProtocol::pop_completed() {
	ERR_FAIL_COND_V(completed.is_empty(), Completed());
	Completed c = completed.front()->get();
	completed.pop_front();
	return c;
}

MCPProtocol::MCPProtocol() {
	server_version = GODOT_VERSION_FULL_CONFIG;
	instructions = MCP_SERVER_INSTRUCTIONS;
}

MCPProtocol::~MCPProtocol() {
	clear();
}
