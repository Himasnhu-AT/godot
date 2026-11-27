/**************************************************************************/
/*  mcp_remote_tool.cpp                                                   */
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

#include "mcp_remote_tool.h"

#include "mcp_types.h"

void MCPRemoteTool::setup(const Ref<MCPClient> &p_client, const String &p_name, const String &p_server_name, const Dictionary &p_tool, bool p_trust_read_only_hint) {
	client = p_client;
	name = p_name;
	server_name = p_server_name;
	remote_name = p_tool.get("name", String());
	const String text = p_tool.get("description", String());
	description = "[" + p_server_name + "] " + (text.is_empty() ? remote_name : text);
	const Variant schema = p_tool.get("inputSchema", Variant());
	if (schema.get_type() == Variant::DICTIONARY) {
		input_schema = Dictionary(schema).duplicate(true);
	}
	if (!input_schema.has("type")) {
		input_schema["type"] = "object";
	}
	if (String(input_schema["type"]) == "object" && !input_schema.has("properties")) {
		input_schema["properties"] = Dictionary();
	}
	risk = risk_from_annotations(p_tool, p_trust_read_only_hint);
}

AIToolResult MCPRemoteTool::execute(const Dictionary &p_args, const AIToolContext &p_context) {
	return AIToolResult::error("Remote MCP tools run asynchronously.");
}

void MCPRemoteTool::execute_async(const Dictionary &p_args, const AIToolContext &p_context, const Callable &p_done) {
	if (client.is_null()) {
		p_done.call(AIToolResult::error(vformat("MCP server '%s' is not available.", server_name)).to_dict());
		return;
	}
	client->call_tool(remote_name, p_args, p_done);
}

String MCPRemoteTool::sanitize_name(const String &p_name) {
	String out;
	for (int i = 0; i < p_name.length(); i++) {
		const char32_t c = p_name[i];
		out += (is_ascii_alphanumeric_char(c) || c == '_' || c == '-') ? c : U'_';
	}
	return out;
}

String MCPRemoteTool::make_server_key(const String &p_server_name, HashSet<String> &r_used) {
	String key = sanitize_name(p_server_name);
	while (key.contains("__")) {
		key = key.replace("__", "_");
	}
	key = key.left(MAX_SERVER_KEY_LENGTH);
	while (key.begins_with("_")) {
		key = key.substr(1);
	}
	while (key.ends_with("_")) {
		key = key.left(key.length() - 1);
	}
	if (key.is_empty()) {
		key = "server";
	}
	String unique = key;
	for (int n = 2; r_used.has(unique); n++) {
		const String suffix = "-" + itos(n);
		unique = key.left(MAX_SERVER_KEY_LENGTH - suffix.length()) + suffix;
	}
	r_used.insert(unique);
	return unique;
}

String MCPRemoteTool::make_tool_name(const String &p_server_key, const String &p_tool_name, HashSet<String> &r_used) {
	String tool = sanitize_name(p_tool_name);
	if (tool.is_empty()) {
		tool = "tool";
	}
	const String base = (String(MCP_REMOTE_TOOL_PREFIX) + p_server_key + "__" + tool).left(64);
	String unique = base;
	for (int n = 2; r_used.has(unique); n++) {
		const String suffix = "_" + itos(n);
		unique = base.left(64 - suffix.length()) + suffix;
	}
	r_used.insert(unique);
	return unique;
}

AIRisk MCPRemoteTool::risk_from_annotations(const Dictionary &p_tool, bool p_trust_read_only_hint) {
	if (!p_trust_read_only_hint) {
		return AIRisk::EXECUTE;
	}
	const Variant annotations = p_tool.get("annotations", Variant());
	if (annotations.get_type() != Variant::DICTIONARY) {
		return AIRisk::EXECUTE;
	}
	const Variant hint = Dictionary(annotations).get("readOnlyHint", false);
	return (hint.get_type() == Variant::BOOL && bool(hint)) ? AIRisk::READ : AIRisk::EXECUTE;
}
