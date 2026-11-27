/**************************************************************************/
/*  mcp_server.h                                                          */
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

// Owned by W3. Interface used by the plugin; keep these public methods.
// Streamable HTTP MCP server bound to 127.0.0.1, with a bearer token and an Origin allowlist.

#include "../core/ai_instance_registry.h"

#include "core/object/object.h"
#include "core/templates/hash_map.h"

class HTTPServerLite;
class MCPProtocol;
struct HTTPLiteRequest;

class MCPServer : public Object {
	GDCLASS(MCPServer, Object);

	static MCPServer *singleton;

	static String _load_or_create_token();

	bool running = false;
	int port = 0;
	String token;

	struct PendingResponse {
		int connection_id = 0;
		bool sse = false;
		String origin; // For CORS headers.
	};

	HTTPServerLite *http = nullptr;
	MCPProtocol *protocol = nullptr;
	AIInstanceRegistry instance_registry;
	HashMap<uint64_t, PendingResponse> pending_responses; // Tool call op id -> waiting HTTP request.
	HashMap<int, String> notification_streams; // GET stream connection id -> session id.
	String allowed_origins_override;
	bool has_allowed_origins_override = false;
	uint32_t tools_hash = 0;
	uint64_t last_tools_check_usec = 0;
	uint64_t last_heartbeat_usec = 0;
	uint64_t last_keepalive_usec = 0;

	void _handle_request(const HTTPLiteRequest &p_request);
	void _handle_post(const HTTPLiteRequest &p_request, const Vector<String> &p_cors);
	void _handle_get(const HTTPLiteRequest &p_request, const Vector<String> &p_cors);
	void _handle_delete(const HTTPLiteRequest &p_request, const Vector<String> &p_cors);
	void _send_json(int p_connection_id, int p_status, const Dictionary &p_body, const Vector<String> &p_headers);
	void _send_empty(int p_connection_id, int p_status, const Vector<String> &p_headers);
	void _deliver_completed();
	void _send_notifications();
	static uint32_t _compute_tools_hash();
	bool _check_host(const HTTPLiteRequest &p_request) const;
	bool _check_auth(const HTTPLiteRequest &p_request) const;
	String _get_allowed_origins() const;
	Vector<String> _cors_headers(const String &p_origin) const;
	static String _shell_quote(const String &p_arg);

protected:
	static void _bind_methods();

public:
	static int port_override; // Set by --mcp-port.
	static MCPServer *get_singleton() { return singleton; }

	// Constant-time comparison (for the bearer token).
	static bool constant_time_equals(const String &p_a, const String &p_b);
	// True for http(s)://localhost|127.0.0.1|[::1][:port], or an exact entry of the comma-separated p_allowed list.
	static bool is_origin_allowed(const String &p_origin, const String &p_allowed);

	// p_port 0 picks a free port (tests).
	Error start(int p_port);
	void stop();
	void poll(uint64_t p_budget_usec);
	bool is_running() const { return running; }
	int get_port() const { return port; }
	String get_url() const;
	String get_token() const { return token; }
	void rotate_token();

	// For the chat dock: { url, token, stdio_command, claude_code_command, claude_code_stdio_command }.
	Dictionary get_connection_info() const;
	// Overrides the "allowed_origins" editor setting (comma-separated origins). Used by tests.
	void set_allowed_origins(const String &p_allowed);
	MCPProtocol *get_protocol() const { return protocol; }
	int get_connection_count() const;

	MCPServer();
	~MCPServer();
};
