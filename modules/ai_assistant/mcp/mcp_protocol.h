/**************************************************************************/
/*  mcp_protocol.h                                                        */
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

#pragma once

// Owned by W3. MCP server-side JSON-RPC logic, independent of the transport: sessions, version negotiation,
// tools/list and tools/call (through AIOpsExecutor). MCPServer maps the results onto HTTP.

#include "../core/ai_types.h" // Also makes Variant complete for mcp_types.h.
#include "mcp_types.h"

#include "core/object/object.h"
#include "core/templates/hash_map.h"
#include "core/templates/list.h"

class MCPProtocol : public Object {
	GDCLASS(MCPProtocol, Object);

public:
	enum ResultKind {
		RESULT_RESPONSE, // "response" is a JSON-RPC message to send now (HTTP 200).
		RESULT_ACCEPTED, // A notification or response was accepted (HTTP 202, no body).
		RESULT_PENDING, // A request runs asynchronously; its response comes from pop_completed() with "op_id".
		RESULT_HTTP_ERROR, // Rejected at the transport level: "http_status", and "response" when not empty.
	};

	struct Result {
		ResultKind kind = RESULT_RESPONSE;
		int http_status = 200;
		Dictionary response;
		uint64_t op_id = 0;
		String session_id; // initialize only: the new session id for the Mcp-Session-Id header.
	};

	struct Completed {
		uint64_t op_id = 0;
		String session_id;
		Dictionary response;
	};

	static constexpr int MAX_SESSIONS = 64;

private:
	struct Session {
		String protocol_version;
		bool initialized = false;
		Dictionary client_info;
		uint64_t created_usec = 0;
	};

	struct PendingCall {
		Variant request_id;
		String session_id;
		bool cancelled = false;
	};

	HashMap<String, Session> sessions;
	HashMap<uint64_t, PendingCall> pending;
	List<Completed> completed;
	String server_version;
	String instructions;

	void _on_op_done(uint64_t p_op_id, const Dictionary &p_result);
	Result _handle_initialize(const Variant &p_id, const Dictionary &p_params);
	Result _handle_tools_call(const Variant &p_id, const Dictionary &p_params, const String &p_session_id);
	void _cancel_pending(const String &p_session_id, const Variant &p_request_id);
	void _evict_oldest_session();

	static Result _http_error(int p_status, int p_code, const String &p_message, const Variant &p_id = Variant());
	static Result _response(const Dictionary &p_message);

public:
	static bool is_supported_version(const String &p_version);
	// The client's version when supported, else the latest one.
	static String negotiate_version(const String &p_client_version);
	// Random hex string (p_bytes random bytes) from the system CSPRNG.
	static String generate_random_hex(int p_bytes);
	// JSON numbers parse as floats: turn integral ids back into ints so they round-trip as "1", not "1.0".
	static Variant normalize_id(const Variant &p_id);
	static bool is_valid_id(const Variant &p_id);

	// p_message is a parsed JSON value. p_session_id and p_protocol_version are the HTTP header values ("" when absent).
	Result handle_message(const Variant &p_message, const String &p_session_id, const String &p_protocol_version = String());
	// Parses p_json, then handle_message(). Parse errors give HTTP 400 with a JSON-RPC parse error.
	Result handle_json(const String &p_json, const String &p_session_id, const String &p_protocol_version = String());

	bool has_session(const String &p_session_id) const { return sessions.has(p_session_id); }
	String get_session_protocol_version(const String &p_session_id) const;
	int get_session_count() const { return sessions.size(); }
	// Removes the session and cancels its queued tool calls. Returns false when it did not exist.
	bool end_session(const String &p_session_id);
	// Drops every session and cancels every pending call.
	void clear();

	int get_pending_count() const { return pending.size(); }
	bool has_completed() const { return !completed.is_empty(); }
	Completed pop_completed();

	String get_instructions() const { return instructions; }
	void set_instructions(const String &p_instructions) { instructions = p_instructions; }

	MCPProtocol();
	~MCPProtocol();
};
