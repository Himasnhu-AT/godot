/**************************************************************************/
/*  ai_tool_registry.cpp                                                  */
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

#include "ai_tool_registry.h"

AIToolRegistry *AIToolRegistry::singleton = nullptr;

void AIToolRegistry::_bind_methods() {
	ADD_SIGNAL(MethodInfo("tools_changed"));
}

bool AIToolRegistry::is_valid_tool_name(const String &p_name) {
	if (p_name.is_empty() || p_name.length() > 64) {
		return false;
	}
	for (int i = 0; i < p_name.length(); i++) {
		const char32_t c = p_name[i];
		if (!(is_ascii_alphanumeric_char(c) || c == '_' || c == '-')) {
			return false;
		}
	}
	return true;
}

Error AIToolRegistry::register_tool(const Ref<AITool> &p_tool) {
	ERR_FAIL_COND_V(p_tool.is_null(), ERR_INVALID_PARAMETER);
	const String name = p_tool->get_name();
	ERR_FAIL_COND_V_MSG(!is_valid_tool_name(name), ERR_INVALID_PARAMETER, "Invalid AI tool name: '" + name + "'.");
	{
		MutexLock lock(mutex);
		if (!tools.has(name)) {
			order.push_back(name);
		}
		tools[name] = p_tool;
	}
	call_deferred(SNAME("emit_signal"), SNAME("tools_changed"));
	return OK;
}

void AIToolRegistry::unregister_tool(const String &p_name) {
	{
		MutexLock lock(mutex);
		if (!tools.erase(p_name)) {
			return;
		}
		order.erase(p_name);
	}
	call_deferred(SNAME("emit_signal"), SNAME("tools_changed"));
}

void AIToolRegistry::unregister_prefix(const String &p_prefix) {
	ERR_FAIL_COND_MSG(p_prefix.is_empty(), "An empty prefix would unregister every tool.");
	bool changed = false;
	{
		MutexLock lock(mutex);
		for (int i = order.size() - 1; i >= 0; i--) {
			if (order[i].begins_with(p_prefix)) {
				tools.erase(order[i]);
				order.remove_at(i);
				changed = true;
			}
		}
	}
	if (changed) {
		call_deferred(SNAME("emit_signal"), SNAME("tools_changed"));
	}
}

bool AIToolRegistry::has_tool(const String &p_name) const {
	MutexLock lock(mutex);
	return tools.has(p_name);
}

Ref<AITool> AIToolRegistry::get_tool(const String &p_name) const {
	MutexLock lock(mutex);
	const Ref<AITool> *t = tools.getptr(p_name);
	return t ? *t : Ref<AITool>();
}

Vector<Ref<AITool>> AIToolRegistry::list_tools(bool p_include_remote) const {
	MutexLock lock(mutex);
	Vector<Ref<AITool>> ret;
	for (const String &name : order) {
		if (!p_include_remote && name.begins_with("mcp__")) {
			continue;
		}
		const Ref<AITool> *tool = tools.getptr(name);
		if (tool) {
			ret.push_back(*tool);
		}
	}
	return ret;
}

Array AIToolRegistry::to_mcp_tools(bool p_include_remote) const {
	Array ret;
	for (const Ref<AITool> &tool : list_tools(p_include_remote)) {
		Dictionary d;
		d["name"] = tool->get_name();
		d["description"] = tool->get_description();
		d["inputSchema"] = tool->get_input_schema();
		Dictionary annotations;
		const AIRisk risk = tool->get_risk();
		annotations["readOnlyHint"] = risk == AIRisk::READ;
		annotations["destructiveHint"] = risk == AIRisk::DESTRUCTIVE;
		// Remote (MCP client) tools reach outside the editor.
		annotations["openWorldHint"] = tool->get_name().begins_with("mcp__");
		d["annotations"] = annotations;
		ret.push_back(d);
	}
	return ret;
}

Vector<AIToolSpec> AIToolRegistry::to_specs(bool p_include_remote) const {
	Vector<AIToolSpec> ret;
	for (const Ref<AITool> &tool : list_tools(p_include_remote)) {
		ret.push_back(tool->get_spec());
	}
	return ret;
}

AIToolRegistry::AIToolRegistry() {
	singleton = this;
}

AIToolRegistry::~AIToolRegistry() {
	if (singleton == this) {
		singleton = nullptr;
	}
}
