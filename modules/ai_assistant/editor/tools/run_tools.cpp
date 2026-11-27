/**************************************************************************/
/*  run_tools.cpp                                                         */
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

#include "../ai_debug_bridge.h"
#include "ai_function_tool.h"
#include "ai_tool_context.h"

#include "core/config/project_settings.h"
#include "core/io/resource_loader.h"
#include "editor/editor_interface.h"
#include "scene/main/node.h"

// game_run / game_stop

static AIToolResult _game_run(const Dictionary &p_args) {
	if (!AIEditorToolContext::has_editor()) {
		return AIToolResult::error("Running the game needs the editor.");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	const String scene = ai_arg_string(p_args, "scene", "main");
	String what;
	if (scene == "main") {
		const String main_scene = GLOBAL_GET("application/run/main_scene");
		if (main_scene.is_empty()) {
			return AIToolResult::error("The project has no main scene. Set application/run/main_scene with project_set_setting, or run 'current'.");
		}
		ei->play_main_scene();
		what = "the main scene (" + main_scene + ")";
	} else if (scene == "current") {
		Node *root = AIEditorToolContext::get_scene_root();
		if (!root) {
			return AIToolResult::error("No scene is open in the editor.");
		}
		if (root->get_scene_file_path().is_empty()) {
			return AIToolResult::error("The edited scene has never been saved; save it before running it.");
		}
		ei->play_current_scene();
		what = "the edited scene (" + root->get_scene_file_path() + ")";
	} else {
		String path;
		const String err = AIEditorToolContext::validate_res_path(scene, path);
		if (!err.is_empty()) {
			return AIToolResult::error(err);
		}
		if (!ResourceLoader::exists(path)) {
			return AIToolResult::error("Scene not found: '" + path + "'.");
		}
		ei->play_custom_scene(path);
		what = path;
	}
	Dictionary d;
	d["scene"] = scene;
	d["errors_since_id"] = AIDebugBridge::get_singleton() ? AIDebugBridge::get_singleton()->get_last_id() : 0;
	return AIToolResult::ok(vformat("Started %s. Read its errors with editor_get_errors {source: \"runtime\", since_id: %d}; capture it with editor_screenshot {target: \"game\"}; stop it with game_stop.", what, d["errors_since_id"]), d);
}

static AIToolResult _game_stop(const Dictionary &p_args) {
	if (!AIEditorToolContext::has_editor()) {
		return AIToolResult::error("Stopping the game needs the editor.");
	}
	if (!EditorInterface::get_singleton()->is_playing_scene()) {
		return AIToolResult::ok("The game is not running.");
	}
	EditorInterface::get_singleton()->stop_playing_scene();
	return AIToolResult::ok("Stopped the game.");
}

// editor_get_errors

static AIToolResult _editor_get_errors(const Dictionary &p_args) {
	AIDebugBridge *bridge = AIDebugBridge::get_singleton();
	if (!bridge) {
		return AIToolResult::error("Error capture is not running.");
	}
	const String source = ai_arg_string(p_args, "source", "all");
	if (source != "all" && source != "editor" && source != "runtime") {
		return AIToolResult::error("'source' must be editor, runtime or all.");
	}
	const uint64_t since_id = MAX(int64_t(0), ai_arg_int(p_args, "since_id", 0));
	const int limit = CLAMP(int(ai_arg_int(p_args, "limit", 50)), 1, 500);
	const Array entries = bridge->get_entries(since_id, source, limit);
	String text;
	for (const Variant &v : entries) {
		const Dictionary e = v;
		String where = String(e.get("file", ""));
		if (int(e.get("line", -1)) >= 0 && !where.is_empty()) {
			where += ":" + itos(int(e["line"]));
		}
		text += vformat("#%d [%s %s] %s%s\n", e.get("id", 0), e.get("source", ""), e.get("type", ""), e.get("message", ""), where.is_empty() ? String() : " (" + where + ")");
		const Array stack = e.get("stack", Array());
		for (int i = 0; i < MIN(stack.size(), 5); i++) {
			const Dictionary frame = stack[i];
			text += vformat("    at %s (%s:%d)\n", frame.get("function", ""), frame.get("file", ""), frame.get("line", 0));
		}
	}
	Dictionary d;
	d["entries"] = entries;
	d["last_id"] = bridge->get_last_id();
	const String header = entries.is_empty() ? vformat("No %s errors since #%d.", source == "all" ? String("new") : source, since_id) : vformat("%d %s entries:", entries.size(), source);
	return AIToolResult::ok(header + vformat(" Pass since_id=%d next time to see only newer ones.\n", d["last_id"]) + text, d);
}

void ai_append_run_tools(Vector<Ref<AITool>> &r_tools) {
	{
		Dictionary props;
		props["scene"] = ai_prop("string", "\"main\" (default), \"current\" (the edited scene) or a res:// scene path.");
		r_tools.push_back(AIFunctionTool::create("game_run", "Runs the game from the editor.",
				AITool::make_schema(props), AIRisk::EXECUTE, &_game_run));
	}
	r_tools.push_back(AIFunctionTool::create("game_stop", "Stops the game started from the editor.",
			AITool::make_schema(Dictionary()), AIRisk::EXECUTE, &_game_stop));
	{
		Dictionary props;
		props["since_id"] = ai_prop("integer", "Only entries newer than this id (from a previous call's last_id).");
		props["source"] = ai_enum_prop({ "all", "editor", "runtime" }, "editor: errors of the editor and tools scripts; runtime: errors of the running game; all (default).");
		props["limit"] = ai_prop("integer", "Maximum number of entries, newest kept (default 50).");
		r_tools.push_back(AIFunctionTool::create("editor_get_errors",
				"Returns recent errors and warnings from the editor and from the running game, with file, line and stack.",
				AITool::make_schema(props), AIRisk::READ, &_editor_get_errors));
	}
}
