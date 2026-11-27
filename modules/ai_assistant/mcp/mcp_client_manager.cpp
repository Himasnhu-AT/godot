/**************************************************************************/
/*  mcp_client_manager.cpp                                                */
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

#include "mcp_client_manager.h"

#include "../core/ai_settings.h"
#include "../core/ai_tool_registry.h"
#include "mcp_remote_tool.h"
#include "mcp_types.h"

#include "core/io/file_access.h"
#include "core/io/json.h"

#ifdef TOOLS_ENABLED
#include "editor/settings/editor_settings.h"
#endif

MCPClientManager *MCPClientManager::singleton = nullptr;

void MCPClientManager::_bind_methods() {
	ADD_SIGNAL(MethodInfo("status_changed"));
}

String MCPClientManager::get_config_path() const {
	if (!config_path_override.is_empty()) {
		return config_path_override;
	}
#ifdef TOOLS_ENABLED
	EditorSettings *es = EditorSettings::get_singleton();
	if (es && es->has_setting(AI_SETTING_MCP_CLIENT_CONFIG_PATH)) {
		const String path = String(es->get_setting(AI_SETTING_MCP_CLIENT_CONFIG_PATH)).strip_edges();
		if (!path.is_empty()) {
			return path;
		}
	}
#endif
	return ai_get_data_dir().path_join("mcp_servers.json");
}

bool MCPClientManager::_trust_read_only_hints() const {
	if (trust_hints_override >= 0) {
		return trust_hints_override > 0;
	}
#ifdef TOOLS_ENABLED
	EditorSettings *es = EditorSettings::get_singleton();
	if (es && es->has_setting(AI_SETTING_MCP_CLIENT_TRUST_READ_ONLY_HINTS)) {
		return bool(es->get_setting(AI_SETTING_MCP_CLIENT_TRUST_READ_ONLY_HINTS));
	}
#endif
	return false;
}

String MCPClientManager::expand_vars(const String &p_text) {
	String out;
	int pos = 0;
	while (pos < p_text.length()) {
		const int start = p_text.find("${", pos);
		if (start < 0) {
			out += p_text.substr(pos);
			break;
		}
		const int end = p_text.find_char('}', start + 2);
		if (end < 0) {
			out += p_text.substr(pos);
			break;
		}
		out += p_text.substr(pos, start - pos);
		const String inner = p_text.substr(start + 2, end - start - 2);
		String name = inner;
		String fallback;
		bool has_fallback = false;
		const int sep = inner.find(":-");
		if (sep >= 0) {
			name = inner.substr(0, sep);
			fallback = inner.substr(sep + 2);
			has_fallback = true;
		}
		name = name.strip_edges();
		String value;
		if (!name.is_empty() && OS::get_singleton()->has_environment(name)) {
			value = OS::get_singleton()->get_environment(name);
		}
		if (value.is_empty() && has_fallback) {
			value = fallback;
		}
		out += value;
		pos = end + 1;
	}
	return out;
}

static String _mcp_config_string(const Variant &p_value) {
	if (p_value.get_type() == Variant::STRING) {
		return MCPClientManager::expand_vars(p_value);
	}
	return MCPClientManager::expand_vars(String(MCPClient::normalize_numbers(p_value)));
}

static Dictionary _mcp_config_string_map(const Variant &p_value, const String &p_what, String &r_error) {
	Dictionary out;
	if (p_value.get_type() == Variant::NIL) {
		return out;
	}
	if (p_value.get_type() != Variant::DICTIONARY) {
		r_error = "\"" + p_what + "\" must be an object of strings.";
		return out;
	}
	const Dictionary src = p_value;
	for (const KeyValue<Variant, Variant> &kv : src) {
		out[String(kv.key)] = _mcp_config_string(kv.value);
	}
	return out;
}

Error MCPClientManager::parse_config(const String &p_json, Vector<ServerConfig> &r_servers, String &r_error) {
	r_servers.clear();
	Ref<JSON> json;
	json.instantiate();
	if (json->parse(p_json) != OK) {
		r_error = vformat("Invalid JSON in the MCP servers config (line %d): %s", json->get_error_line(), json->get_error_message());
		return ERR_PARSE_ERROR;
	}
	const Variant root_v = json->get_data();
	if (root_v.get_type() != Variant::DICTIONARY) {
		r_error = "The MCP servers config must be a JSON object with an \"mcpServers\" object.";
		return ERR_PARSE_ERROR;
	}
	const Dictionary root = root_v;
	const Variant servers_v = root.get("mcpServers", Dictionary());
	if (servers_v.get_type() != Variant::DICTIONARY) {
		r_error = "\"mcpServers\" must be an object.";
		return ERR_PARSE_ERROR;
	}
	const Dictionary entries = servers_v;
	for (const KeyValue<Variant, Variant> &kv : entries) {
		ServerConfig c;
		c.name = String(kv.key);
		if (kv.value.get_type() != Variant::DICTIONARY) {
			c.error = "The server entry must be an object.";
			c.fingerprint = "invalid";
			r_servers.push_back(c);
			continue;
		}
		const Dictionary raw = kv.value;
		c.disabled = bool(raw.get("disabled", false)) || !bool(raw.get("enabled", true));
		String type = String(raw.get("type", String())).strip_edges().to_lower();
		if (type.is_empty()) {
			type = raw.has("url") ? "http" : "stdio";
		}
		Dictionary fingerprint;
		if (type == "stdio") {
			c.transport = "stdio";
			c.command = _mcp_config_string(raw.get("command", String())).strip_edges();
			if (c.command.is_empty()) {
				c.error = "A stdio server needs a \"command\".";
			}
			const Variant args_v = raw.get("args", Array());
			if (args_v.get_type() == Variant::ARRAY) {
				const Array args = args_v;
				for (int i = 0; i < args.size(); i++) {
					c.args.push_back(_mcp_config_string(args[i]));
				}
			} else {
				c.error = "\"args\" must be an array of strings.";
			}
			c.env = _mcp_config_string_map(raw.get("env", Variant()), "env", c.error);
			fingerprint["command"] = c.command;
			fingerprint["args"] = c.args;
			fingerprint["env"] = c.env;
		} else if (type == "http" || type == "streamable-http" || type == "streamable_http" || type == "streamablehttp") {
			c.transport = "http";
			c.url = _mcp_config_string(raw.get("url", String())).strip_edges();
			if (!c.url.begins_with("http://") && !c.url.begins_with("https://")) {
				c.error = "An http server needs a \"url\" starting with http:// or https://.";
			}
			c.headers = _mcp_config_string_map(raw.get("headers", Variant()), "headers", c.error);
			fingerprint["url"] = c.url;
			fingerprint["headers"] = c.headers;
		} else if (type == "sse") {
			c.transport = "sse";
			c.error = "The legacy SSE transport is not supported. Use the server's Streamable HTTP endpoint (\"type\": \"http\").";
		} else {
			c.transport = type;
			c.error = vformat("Unknown server type '%s' (expected \"stdio\" or \"http\").", type);
		}
		fingerprint["transport"] = c.transport;
		fingerprint["disabled"] = c.disabled;
		fingerprint["error"] = c.error;
		c.fingerprint = JSON::stringify(fingerprint, "", true);
		r_servers.push_back(c);
	}
	return OK;
}

Error MCPClientManager::reload() {
	const String path = get_config_path();
	if (!FileAccess::exists(path)) {
		if (path == ai_get_data_dir().path_join("mcp_servers.json")) {
			Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
			if (f.is_valid()) {
				f->store_string("{\n\t\"mcpServers\": {}\n}\n");
			}
		} else {
			config_error = vformat("MCP servers config not found: %s", path);
			_check_status_changed();
			return ERR_FILE_NOT_FOUND;
		}
	}
	Error err = OK;
	const String text = FileAccess::get_file_as_string(path, &err);
	if (err != OK) {
		config_error = vformat("Could not read the MCP servers config: %s", path);
		_check_status_changed();
		return err;
	}
	return apply_config(text);
}

Error MCPClientManager::apply_config(const String &p_json) {
	Vector<ServerConfig> configs;
	String parse_error;
	if (parse_config(p_json, configs, parse_error) != OK) {
		// Keep the running servers: a typo in the file should not drop working tools.
		config_error = parse_error;
		_check_status_changed();
		return ERR_PARSE_ERROR;
	}
	config_error = String();

	HashSet<String> names;
	for (const ServerConfig &c : configs) {
		names.insert(c.name);
	}
	for (int i = order.size() - 1; i >= 0; i--) {
		if (names.has(order[i])) {
			continue;
		}
		Server &s = servers[order[i]];
		_stop(s);
		used_keys.erase(s.key);
		servers.erase(order[i]);
	}

	order.clear();
	for (const ServerConfig &c : configs) {
		order.push_back(c.name);
		Server *s = servers.getptr(c.name);
		if (s && s->config.fingerprint == c.fingerprint && !s->gave_up) {
			continue; // Unchanged and running (or waiting to reconnect).
		}
		if (!s) {
			Server fresh;
			fresh.key = MCPRemoteTool::make_server_key(c.name, used_keys);
			servers.insert(c.name, fresh);
			s = servers.getptr(c.name);
		} else {
			_stop(*s);
		}
		s->config = c;
		s->failures = 0;
		s->gave_up = false;
		s->retry_at_usec = 0;
		s->error = c.error;
		if (!c.disabled && c.error.is_empty()) {
			_start(*s);
		}
	}
	_check_status_changed();
	return OK;
}

void MCPClientManager::_start(Server &r_server) {
	Ref<MCPClient> client;
	client.instantiate();
	client->set_server_name(r_server.config.name);
	client->set_timeouts(default_timeout_ms, MCPClient::TOOL_CALL_TIMEOUT_MS);
	if (r_server.config.transport == "stdio") {
		client->set_transport(memnew(MCPStdioTransport(r_server.config.command, r_server.config.args, r_server.config.env)));
	} else {
		client->set_transport(memnew(MCPHttpTransport(r_server.config.url, r_server.config.headers)));
	}
	r_server.client = client;
	r_server.retry_at_usec = 0;
	r_server.registered_tools_version = 0;
	client->connect_to_server(); // Failures show up as STATE_ERROR in poll().
}

void MCPClientManager::_stop(Server &r_server) {
	_unregister_tools(r_server);
	if (r_server.client.is_valid()) {
		r_server.client->disconnect_from_server();
		r_server.client.unref();
	}
	r_server.retry_at_usec = 0;
}

void MCPClientManager::_unregister_tools(Server &r_server) {
	r_server.tool_count = 0;
	r_server.registered_tools_version = 0;
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	if (registry) {
		registry->unregister_prefix(String(MCP_REMOTE_TOOL_PREFIX) + r_server.key + "__");
	}
}

void MCPClientManager::_register_tools(Server &r_server) {
	_unregister_tools(r_server);
	r_server.registered_tools_version = r_server.client->get_tools_version();
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	ERR_FAIL_NULL(registry);
	const bool trust = _trust_read_only_hints();
	HashSet<String> used;
	const Array tools = r_server.client->get_tools();
	for (int i = 0; i < tools.size(); i++) {
		const Dictionary tool = tools[i];
		Ref<MCPRemoteTool> remote;
		remote.instantiate();
		remote->setup(r_server.client, MCPRemoteTool::make_tool_name(r_server.key, tool.get("name", String()), used), r_server.config.name, tool, trust);
		if (registry->register_tool(remote) == OK) {
			r_server.tool_count++;
		}
	}
}

void MCPClientManager::stop_all() {
	for (const String &name : order) {
		_stop(servers[name]);
	}
	servers.clear();
	order.clear();
	used_keys.clear();
	config_error = String();
	_check_status_changed();
}

void MCPClientManager::poll() {
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	for (const String &name : order) {
		Server *s = servers.getptr(name);
		if (!s || s->config.disabled || !s->config.error.is_empty()) {
			continue;
		}
		if (s->client.is_null()) {
			if (s->retry_at_usec > 0 && now >= s->retry_at_usec) {
				_start(*s);
			}
			continue;
		}
		s->client->poll();
		const MCPClient::State state = s->client->get_state();
		if (state == MCPClient::STATE_READY) {
			if (s->client->get_tools_version() != s->registered_tools_version) {
				_register_tools(*s);
			}
			if (s->failures > 0 && now - s->client->get_ready_since_usec() > STABLE_READY_USEC) {
				s->failures = 0;
			}
			s->error = String();
		} else if (state == MCPClient::STATE_ERROR || state == MCPClient::STATE_DISCONNECTED) {
			s->error = s->client->get_error();
			_stop(*s);
			s->failures++;
			if (s->failures <= MAX_RECONNECT_ATTEMPTS) {
				s->retry_at_usec = now + (RECONNECT_BASE_DELAY_USEC << (s->failures - 1));
			} else {
				s->gave_up = true;
			}
		}
	}
	_check_status_changed();
}

Dictionary MCPClientManager::_server_status(const Server &p_server) const {
	Dictionary d;
	d["name"] = p_server.config.name;
	d["transport"] = p_server.config.transport;
	String state;
	String error = p_server.error;
	if (!p_server.config.error.is_empty()) {
		state = "error";
		error = p_server.config.error;
	} else if (p_server.config.disabled) {
		state = "stopped";
	} else if (p_server.client.is_valid()) {
		state = MCPClient::state_to_string(p_server.client->get_state());
	} else if (p_server.retry_at_usec > 0) {
		state = "connecting";
		error += vformat(" (reconnect attempt %d of %d)", p_server.failures, MAX_RECONNECT_ATTEMPTS);
	} else if (p_server.gave_up) {
		state = "error";
	} else {
		state = "stopped";
	}
	d["state"] = state;
	d["error"] = error.strip_edges();
	d["tool_count"] = p_server.tool_count;
	return d;
}

Array MCPClientManager::get_status() const {
	Array ret;
	for (const String &name : order) {
		const Server *s = servers.getptr(name);
		if (s) {
			ret.push_back(_server_status(*s));
		}
	}
	return ret;
}

void MCPClientManager::_check_status_changed() {
	const String status = JSON::stringify(get_status(), "", false) + config_error;
	if (status != last_status) {
		last_status = status;
		emit_signal(SNAME("status_changed"));
	}
}

String MCPClientManager::get_server_log(const String &p_name) const {
	const Server *s = servers.getptr(p_name);
	if (!s || s->client.is_null()) {
		return String();
	}
	return s->client->get_log();
}

Ref<MCPClient> MCPClientManager::get_client(const String &p_name) const {
	const Server *s = servers.getptr(p_name);
	return s ? s->client : Ref<MCPClient>();
}

MCPClientManager::MCPClientManager() {
	singleton = this;
#ifdef TOOLS_ENABLED
	if (EditorSettings::get_singleton()) {
		EDITOR_DEF(AI_SETTING_MCP_CLIENT_TRUST_READ_ONLY_HINTS, false);
	}
#endif
}

MCPClientManager::~MCPClientManager() {
	stop_all();
	if (singleton == this) {
		singleton = nullptr;
	}
}
