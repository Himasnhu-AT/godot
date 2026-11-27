/**************************************************************************/
/*  mcp_remote_tool.h                                                     */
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

// Owned by W4. A tool of an external MCP server, registered in AIToolRegistry as "mcp__<server>__<tool>".

#include "../core/ai_tool.h"
#include "mcp_client.h"

#include "core/templates/hash_set.h"

class MCPRemoteTool : public AITool {
	GDCLASS(MCPRemoteTool, AITool);

	Ref<MCPClient> client;
	String name;
	String remote_name;
	String server_name;
	String description;
	Dictionary input_schema;
	AIRisk risk = AIRisk::EXECUTE;

public:
	static constexpr int MAX_SERVER_KEY_LENGTH = 20;

	// p_tool is one entry of the server's tools/list result.
	void setup(const Ref<MCPClient> &p_client, const String &p_name, const String &p_server_name, const Dictionary &p_tool, bool p_trust_read_only_hint);

	virtual String get_name() const override { return name; }
	virtual String get_description() const override { return description; }
	virtual Dictionary get_input_schema() const override { return input_schema; }
	virtual AIRisk get_risk() const override { return risk; }
	virtual bool is_async() const override { return true; }
	virtual AIToolResult execute(const Dictionary &p_args, const AIToolContext &p_context) override;
	virtual void execute_async(const Dictionary &p_args, const AIToolContext &p_context, const Callable &p_done) override;

	String get_remote_name() const { return remote_name; }
	String get_server_name() const { return server_name; }

	// Characters outside [A-Za-z0-9_-] become '_'.
	static String sanitize_name(const String &p_name);
	// Server part of tool names: sanitized, no "__" runs, no leading/trailing '_', at most MAX_SERVER_KEY_LENGTH
	// characters, unique within p_used (a "-2", "-3"... suffix), so "mcp__<key>__" never prefixes another
	// server's tool names. Adds the result to r_used.
	static String make_server_key(const String &p_server_name, HashSet<String> &r_used);
	// "mcp__<key>__<tool>" capped at 64 characters, unique within r_used (a "_2", "_3"... suffix). Adds it to r_used.
	static String make_tool_name(const String &p_server_key, const String &p_tool_name, HashSet<String> &r_used);
	// EXECUTE unless the server marks the tool readOnlyHint and the user trusts such hints.
	static AIRisk risk_from_annotations(const Dictionary &p_tool, bool p_trust_read_only_hint);
};
