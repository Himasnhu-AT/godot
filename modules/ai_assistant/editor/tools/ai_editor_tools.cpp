/**************************************************************************/
/*  ai_editor_tools.cpp                                                   */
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

#include "ai_editor_tools.h"

#include "../../core/ai_tool_registry.h"
#include "../ai_debug_bridge.h"
#include "ai_function_tool.h"

void ai_append_game_tools(Vector<Ref<AITool>> &r_tools); // game_tools.cpp (live game-play tools).

static Vector<String> registered_tools;
static AIDebugBridge *debug_bridge = nullptr;

void ai_register_editor_tools() {
	if (!debug_bridge) {
		debug_bridge = memnew(AIDebugBridge);
	}
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	ERR_FAIL_NULL(registry);
	Vector<Ref<AITool>> tools;
	ai_append_scene_tools(tools);
	ai_append_node_tools(tools);
	ai_append_fs_tools(tools);
	ai_append_script_tools(tools);
	ai_append_run_tools(tools);
	ai_append_view_tools(tools);
	ai_append_game_tools(tools);
	for (const Ref<AITool> &tool : tools) {
		if (registry->register_tool(tool) == OK && !registered_tools.has(tool->get_name())) {
			registered_tools.push_back(tool->get_name());
		}
	}
}

void ai_unregister_editor_tools() {
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	if (registry) {
		for (const String &name : registered_tools) {
			registry->unregister_tool(name);
		}
	}
	registered_tools.clear();
	if (debug_bridge) {
		memdelete(debug_bridge);
		debug_bridge = nullptr;
	}
}
