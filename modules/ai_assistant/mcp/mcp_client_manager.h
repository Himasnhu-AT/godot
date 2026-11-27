/**************************************************************************/
/*  mcp_client_manager.h                                                  */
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

// Owned by W4. Interface used by the plugin; keep these public methods.
// Loads mcp_servers.json (Claude-compatible: {"mcpServers": {"name": {"command", "args", "env", "disabled"} |
// {"type": "http", "url", "headers"}}}), connects to each server and registers its tools as
// "mcp__<server>__<tool>" in AIToolRegistry. "${VAR}" and "${VAR:-default}" in command, args, env, url and headers
// expand from the editor's environment.

#include "mcp_client.h"

#include "core/object/object.h"
#include "core/templates/hash_set.h"
#include "core/variant/array.h"

// Trust "readOnlyHint" annotations of remote tools (they then run without approval in the default mode).
#define AI_SETTING_MCP_CLIENT_TRUST_READ_ONLY_HINTS "ai_assistant/mcp_client/trust_read_only_hints"

class MCPClientManager : public Object {
	GDCLASS(MCPClientManager, Object);

	static MCPClientManager *singleton;

public:
	static constexpr int MAX_RECONNECT_ATTEMPTS = 3;
	static constexpr uint64_t RECONNECT_BASE_DELAY_USEC = 1000000;
	static constexpr uint64_t STABLE_READY_USEC = 60000000; // Ready this long: the reconnect counter resets.

	struct ServerConfig {
		String name;
		String transport; // "stdio" or "http".
		String command;
		Vector<String> args;
		Dictionary env;
		String url;
		Dictionary headers;
		bool disabled = false;
		String error; // Set when the entry is invalid.
		String fingerprint; // Detects changed entries on reload (holds expanded values: never print it).
	};

private:
	struct Server {
		ServerConfig config;
		String key; // Sanitized server name used in tool names.
		Ref<MCPClient> client;
		uint64_t registered_tools_version = 0;
		int tool_count = 0;
		int failures = 0;
		uint64_t retry_at_usec = 0;
		bool gave_up = false;
		String error;
	};

	HashMap<String, Server> servers;
	Vector<String> order;
	HashSet<String> used_keys;
	String config_error;
	String last_status;
	String config_path_override;
	int trust_hints_override = -1;
	int default_timeout_ms = MCPClient::DEFAULT_TIMEOUT_MS;

	void _start(Server &r_server);
	void _stop(Server &r_server);
	void _register_tools(Server &r_server);
	void _unregister_tools(Server &r_server);
	bool _trust_read_only_hints() const;
	Dictionary _server_status(const Server &p_server) const;
	void _check_status_changed();

protected:
	static void _bind_methods();

public:
	static MCPClientManager *get_singleton() { return singleton; }

	// Empty setting: <ai_get_data_dir()>/mcp_servers.json (created as {"mcpServers": {}} when missing).
	String get_config_path() const;
	// Reads the config file: stops removed servers, (re)starts new and changed ones.
	Error reload();
	// Same as reload() with the given JSON text.
	Error apply_config(const String &p_json);
	// Stops every server and forgets the config until the next reload().
	void stop_all();
	// Main thread, every frame: drives connections, registers tools, reconnects crashed servers.
	void poll();
	// [{ name, transport, state ("connecting"|"ready"|"error"|"stopped"), error, tool_count }]
	Array get_status() const;
	String get_config_error() const { return config_error; }
	// stderr of a stdio server (capped). For diagnostics in the UI.
	String get_server_log(const String &p_name) const;
	Ref<MCPClient> get_client(const String &p_name) const;

	// Tests.
	void set_config_path_override(const String &p_path) { config_path_override = p_path; }
	void set_trust_read_only_hints_override(int p_trust) { trust_hints_override = p_trust; } // -1: editor setting.
	void set_default_timeout_ms(int p_ms) { default_timeout_ms = p_ms; }

	static Error parse_config(const String &p_json, Vector<ServerConfig> &r_servers, String &r_error);
	static String expand_vars(const String &p_text);

	MCPClientManager();
	~MCPClientManager();
};
