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
#include "../ai_game_debugger_plugin.h"
#include "ai_function_tool.h"
#include "ai_tool_context.h"

#include "core/config/project_settings.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "editor/editor_interface.h"
#include "editor/run/editor_run_bar.h"
#include "scene/main/node.h"
#include "servers/display/display_server.h"

// game_run / game_stop

static AIToolResult _game_run(const Dictionary &p_args) {
	if (!AIEditorToolContext::has_editor()) {
		return AIToolResult::error("Running the game needs the editor.");
	}
	EditorRunBar *run_bar = EditorRunBar::get_singleton();
	if (!run_bar) {
		return AIToolResult::error("Running the game needs the editor's run bar.");
	}
	const String scene = ai_arg_string(p_args, "scene", "main");
	// A headless editor must not open a game window (it would take the focus and maybe the mouse), so its games
	// are headless too unless asked otherwise. Headless games have no renderer: no game_screenshot.
	const bool editor_headless = DisplayServer::get_singleton() && DisplayServer::get_singleton()->get_name() == "headless";
	const bool headless = ai_arg_bool(p_args, "headless", editor_headless);
	Vector<String> play_args;
	if (headless) {
		play_args.push_back("--headless");
	}
	String what;
	if (scene == "main") {
		const String main_scene = GLOBAL_GET("application/run/main_scene");
		if (main_scene.is_empty()) {
			return AIToolResult::error("The project has no main scene. Set application/run/main_scene with project_set_setting, or run 'current'.");
		}
		run_bar->play_main_scene(false, play_args);
		what = "the main scene (" + main_scene + ")";
	} else if (scene == "current") {
		Node *root = AIEditorToolContext::get_scene_root();
		if (!root) {
			return AIToolResult::error("No scene is open in the editor.");
		}
		if (root->get_scene_file_path().is_empty()) {
			return AIToolResult::error("The edited scene has never been saved; save it before running it.");
		}
		run_bar->play_current_scene(false, play_args);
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
		run_bar->play_custom_scene(path, play_args);
		what = path;
	}
	Dictionary d;
	d["scene"] = scene;
	d["errors_since_id"] = AIDebugBridge::get_singleton() ? AIDebugBridge::get_singleton()->get_last_id() : 0;
	d["headless"] = headless;
	AIGameRequestRouter *router = AIGameRequestRouter::get_singleton();
	d["output_since_id"] = router ? router->get_last_output_id() : 0;
	return AIToolResult::ok(vformat("Started %s%s. Play it with game_status, game_screenshot, game_input and game_get_tree; read its output with game_get_output {since_id: %d} and its errors with editor_get_errors {source: \"runtime\", since_id: %d}; stop it with game_stop.", what, headless ? String(" headless (no renderer, so no screenshots)") : String(), d["output_since_id"], d["errors_since_id"]), d);
}

static void _on_game_ready(const Dictionary &p_ready, const Dictionary &p_started, const Callable &p_done) {
	AIToolResult started = AIToolResult::from_dict(p_started);
	if (!bool(p_ready.get("ok", false))) {
		p_done.call(AIToolResult::error(started.text + "\nBut: " + String(p_ready.get("error", "the game did not become ready."))).to_dict());
		return;
	}
	const Dictionary status = p_ready.get("status", Dictionary());
	started.structured["ready"] = true;
	started.structured["status"] = status;
	const Dictionary scene = status.get("current_scene", Dictionary());
	const PackedStringArray actions = status.get("actions", PackedStringArray());
	started.text += vformat("\nThe game is ready: scene %s, renderer: %s, mouse %s.", scene.get("file", "?"), bool(status.get("has_renderer", false)) ? "yes" : "no", status.get("mouse_mode", "?"));
	if (!actions.is_empty()) {
		started.text += " Input actions: " + String(", ").join(actions) + ".";
	}
	p_done.call(started.to_dict());
}

static void _game_run_async(const Dictionary &p_args, const Callable &p_done) {
	const AIToolResult started = _game_run(p_args);
	if (started.is_error || !ai_arg_bool(p_args, "wait_ready", false)) {
		p_done.call(started.to_dict());
		return;
	}
	AIGameRequestRouter *router = AIGameRequestRouter::get_singleton();
	if (!router) {
		p_done.call(AIToolResult::error(started.text + "\nBut the game bridge is not available, so wait_ready cannot tell when the game is ready.").to_dict());
		return;
	}
	const uint64_t timeout = uint64_t(CLAMP(ai_arg_int(p_args, "timeout_ms", 60000), int64_t(1000), int64_t(300000)));
	router->wait_ready(timeout, callable_mp_static(&_on_game_ready).bind(started.to_dict(), p_done), OS::get_singleton()->get_ticks_msec());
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
		props["wait_ready"] = ai_prop("boolean", "Answer only once the game is connected and its AI bridge answers (default false), so game_input and game_screenshot work right away.");
		props["timeout_ms"] = ai_prop("integer", "With wait_ready: how long to wait for the game (default 60000; big projects load slowly).");
		props["headless"] = ai_prop("boolean", "Run the game without a window or renderer (default: true when the editor itself is headless, otherwise false). Headless games cannot be screenshotted.");
		r_tools.push_back(AIFunctionTool::create("game_run", "Runs the game from the editor. With wait_ready, answers once the game can be played with the game_* tools.",
				AITool::make_schema(props), AIRisk::EXECUTE, &_game_run, &_game_run_async));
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
