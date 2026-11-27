/**************************************************************************/
/*  ai_tool_registry.h                                                    */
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

// FROZEN CONTRACT (milestone 1). Implementation owned by W2 (editor tools).

#include "ai_tool.h"

#include "core/object/object.h"
#include "core/os/mutex.h"
#include "core/templates/hash_map.h"

class AIToolRegistry : public Object {
	GDCLASS(AIToolRegistry, Object);

	static AIToolRegistry *singleton;

	mutable Mutex mutex;
	HashMap<String, Ref<AITool>> tools;
	Vector<String> order; // Registration order, for stable listings.

protected:
	static void _bind_methods();

public:
	static AIToolRegistry *get_singleton() { return singleton; }

	// Names must match ^[a-zA-Z0-9_-]{1,64}$ (the strictest provider rule). Remote MCP tools are
	// registered as "mcp__<server>__<tool>".
	Error register_tool(const Ref<AITool> &p_tool);
	void unregister_tool(const String &p_name);
	void unregister_prefix(const String &p_prefix);
	bool has_tool(const String &p_name) const;
	Ref<AITool> get_tool(const String &p_name) const;
	Vector<Ref<AITool>> list_tools(bool p_include_remote = true) const;

	static bool is_valid_tool_name(const String &p_name);

	// MCP tools/list entries: { name, description, inputSchema, annotations }.
	Array to_mcp_tools(bool p_include_remote = false) const;
	Vector<AIToolSpec> to_specs(bool p_include_remote = true) const;

	AIToolRegistry();
	~AIToolRegistry();
};
