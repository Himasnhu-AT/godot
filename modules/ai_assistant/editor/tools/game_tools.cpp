/**************************************************************************/
/*  game_tools.cpp                                                        */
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

// Owned by workstream P (live game-play tools). The game_* tools talk to the running game through
// AIGameRequestRouter (editor/ai_game_debugger_plugin.h) and the game-side bridge (runtime/ai_game_bridge.h).

#include "../ai_game_debugger_plugin.h"
#include "ai_function_tool.h"

#include "core/crypto/crypto_core.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"

static constexpr uint64_t BASE_TIMEOUT_MSEC = AIGameRequestRouter::DEFAULT_TIMEOUT_MSEC;

static String _json(const Variant &p_value) {
	return JSON::stringify(p_value, "", false);
}

static AIToolResult _reply_to_result(const String &p_command, const Dictionary &p_reply) {
	if (!bool(p_reply.get("ok", false))) {
		return AIToolResult::error(p_reply.get("error", "The game bridge failed without a message."));
	}
	Dictionary data = p_reply.duplicate();
	data.erase("ok");

	if (p_command == "screenshot") {
		const PackedByteArray bytes = data.get("data", PackedByteArray());
		data.erase("data");
		if (bytes.is_empty()) {
			return AIToolResult::error("The game sent an empty screenshot.");
		}
		AIToolResult r = AIToolResult::ok(vformat("Screenshot of the running game (%dx%d %s, frame %d).", data.get("width", 0), data.get("height", 0), String(data.get("format", "jpeg")).to_upper(), data.get("frame", 0)), data);
		Dictionary image;
		image["media_type"] = data.get("media_type", "image/jpeg");
		image["data"] = CryptoCore::b64_encode_str(bytes.ptr(), bytes.size());
		r.images.push_back(image);
		return r;
	}
	if (p_command == "status") {
		const Dictionary scene = data.get("current_scene", Dictionary());
		const PackedStringArray actions = data.get("actions", PackedStringArray());
		String text = vformat("Game running: scene %s, %d fps, %s, window %s, mouse %s, renderer: %s.",
				scene.is_empty() ? String("(none)") : String(scene.get("file", scene.get("path", ""))),
				data.get("fps", 0), bool(data.get("paused", false)) ? "PAUSED" : "not paused",
				_json(data.get("window_size", Array())), data.get("mouse_mode", "?"),
				bool(data.get("has_renderer", false)) ? "yes" : "no (headless: game_screenshot is unavailable)");
		text += actions.is_empty() ? String(" No custom input actions.") : " Input actions: " + String(", ").join(actions) + ".";
		return AIToolResult::ok(text + "\n" + _json(data), data);
	}
	if (p_command == "tree") {
		const String tree_text = data.get("text", String());
		data.erase("text");
		String header = vformat("%d nodes under %s", data.get("count", 0), data.get("root", ""));
		if (bool(data.get("truncated", false))) {
			header += " (truncated: narrow it with root, depth, type or name_contains)";
		}
		return AIToolResult::ok(header + ":\n" + tree_text, data);
	}
	if (p_command == "input") {
		return ai_ok_with_json(vformat("Played %d steps (%d input events) in %d ms over %d frames.", data.get("steps", 0), data.get("events", 0), data.get("duration_ms", 0), data.get("frames", 0)), data);
	}
	if (p_command == "wait") {
		return ai_ok_with_json(vformat("Waited %d ms (%d frames).", data.get("waited_ms", 0), data.get("frames", 0)), data);
	}
	if (p_command == "get") {
		const Dictionary node = data.get("node", Dictionary());
		return ai_ok_with_json("Node " + String(node.get("path", "")) + ":", data);
	}
	if (p_command == "set") {
		return ai_ok_with_json("Set on " + String(data.get("node", "")) + " (live game only; the scene file is unchanged):", data);
	}
	if (p_command == "call") {
		return ai_ok_with_json(vformat("%s.%s() returned:", data.get("node", ""), data.get("method", "")), data);
	}
	return ai_ok_with_json("Done.", data);
}

static void _on_game_reply(const Dictionary &p_reply, const String &p_command, const Callable &p_done) {
	p_done.call(_reply_to_result(p_command, p_reply).to_dict());
}

static void _send(const String &p_command, const Dictionary &p_args, uint64_t p_timeout_msec, const Callable &p_done) {
	AIGameRequestRouter *router = AIGameRequestRouter::get_singleton();
	if (!router) {
		p_done.call(AIToolResult::error("The game bridge is not available: it needs the editor and its debugger.").to_dict());
		return;
	}
	router->request(p_command, p_args, p_timeout_msec, callable_mp_static(&_on_game_reply).bind(p_command, p_done), OS::get_singleton()->get_ticks_msec());
}

// Rough duration of an input sequence, so the request does not time out while the game is still playing it.
static uint64_t _input_duration_msec(const Array &p_steps) {
	uint64_t total = 0;
	for (const Variant &v : p_steps) {
		if (v.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary d = v;
		static const char *keys[] = { "hold_ms", "ms", "duration_ms" };
		for (const char *key : keys) {
			const Variant n = d.get(key, Variant());
			if (n.get_type() == Variant::INT || n.get_type() == Variant::FLOAT) {
				total += uint64_t(MAX(0.0, double(n)));
			}
		}
		const Variant frames = d.get("frames", Variant());
		if (frames.get_type() == Variant::INT || frames.get_type() == Variant::FLOAT) {
			total += uint64_t(MAX(0.0, double(frames))) * 50;
		}
		const Variant hold_frames = d.get("hold_frames", Variant());
		if (hold_frames.get_type() == Variant::INT || hold_frames.get_type() == Variant::FLOAT) {
			total += uint64_t(MAX(0.0, double(hold_frames))) * 50;
		}
		total += 150; // Default holds and one frame per step.
	}
	return MIN(total, uint64_t(120000));
}

static void _game_screenshot(const Dictionary &p_args, const Callable &p_done) {
	_send("screenshot", p_args, BASE_TIMEOUT_MSEC, p_done);
}

static void _game_input(const Dictionary &p_args, const Callable &p_done) {
	const Array steps = p_args.get("steps", Array());
	_send("input", p_args, BASE_TIMEOUT_MSEC + _input_duration_msec(steps), p_done);
}

static void _game_get_tree(const Dictionary &p_args, const Callable &p_done) {
	_send("tree", p_args, BASE_TIMEOUT_MSEC, p_done);
}

static void _game_get_properties(const Dictionary &p_args, const Callable &p_done) {
	_send("get", p_args, BASE_TIMEOUT_MSEC, p_done);
}

static void _game_set_properties(const Dictionary &p_args, const Callable &p_done) {
	_send("set", p_args, BASE_TIMEOUT_MSEC, p_done);
}

static void _game_call_method(const Dictionary &p_args, const Callable &p_done) {
	_send("call", p_args, BASE_TIMEOUT_MSEC, p_done);
}

static void _game_status(const Dictionary &p_args, const Callable &p_done) {
	_send("status", Dictionary(), BASE_TIMEOUT_MSEC, p_done);
}

static void _game_wait(const Dictionary &p_args, const Callable &p_done) {
	const uint64_t ms = uint64_t(MAX(int64_t(0), ai_arg_int(p_args, "ms", 0)));
	const uint64_t frames = uint64_t(MAX(int64_t(0), ai_arg_int(p_args, "frames", 0)));
	if (ms == 0 && frames == 0) {
		p_done.call(AIToolResult::error("Give 'ms' (up to 60000) or 'frames' (up to 3600).").to_dict());
		return;
	}
	_send("wait", p_args, BASE_TIMEOUT_MSEC + MIN(ms, uint64_t(60000)) + MIN(frames, uint64_t(3600)) * 50, p_done);
}

static AIToolResult _game_get_output(const Dictionary &p_args) {
	AIGameRequestRouter *router = AIGameRequestRouter::get_singleton();
	if (!router) {
		return AIToolResult::error("The game bridge is not available: it needs the editor and its debugger.");
	}
	const uint64_t since_id = uint64_t(MAX(int64_t(0), ai_arg_int(p_args, "since_id", 0)));
	const int limit = CLAMP(int(ai_arg_int(p_args, "limit", 100)), 1, 1000);
	const bool errors_only = ai_arg_bool(p_args, "errors_only", false);
	const Array all = router->get_output(since_id, errors_only ? 1000 : limit);
	Array lines;
	String text;
	for (const Variant &v : all) {
		const Dictionary l = v;
		const String type = l.get("type", "log");
		if (errors_only && type != "error" && type != "warning") {
			continue;
		}
		lines.push_back(l);
	}
	while (lines.size() > limit) {
		lines.remove_at(0);
	}
	for (const Variant &v : lines) {
		const Dictionary l = v;
		text += vformat("#%d [%s] %s\n", l.get("id", 0), l.get("type", ""), String(l.get("text", "")).strip_edges(false, true));
	}
	Dictionary d;
	d["lines"] = lines;
	d["last_id"] = router->get_last_output_id();
	const String header = lines.is_empty() ? vformat("No new game output since #%d.", since_id) : vformat("%d lines of game output:", lines.size());
	return AIToolResult::ok(header + vformat(" Pass since_id=%d next time to see only newer lines.\n", d["last_id"]) + text, d);
}

static Dictionary _number_array_prop(const String &p_description) {
	return ai_array_prop("number", p_description);
}

static Dictionary _input_step_schema() {
	Dictionary props;
	props["type"] = ai_enum_prop({ "action", "key", "mouse_motion", "mouse_button", "wait" }, "Kind of step.");
	props["action"] = ai_prop("string", "action: an Input Map action name (see game_status 'actions'), e.g. \"move_forward\", \"jump\".");
	props["strength"] = ai_prop("number", "action: 0..1 (default 1).");
	props["key"] = ai_prop("string", "key: key name such as \"W\", \"Space\", \"Shift\", \"Escape\", \"Up\", \"F1\" (\"Shift+W\" also works).");
	props["keycode"] = ai_prop("integer", "key: Godot Key code, instead of 'key'.");
	props["shift"] = ai_prop("boolean", "key: hold Shift.");
	props["ctrl"] = ai_prop("boolean", "key: hold Ctrl.");
	props["alt"] = ai_prop("boolean", "key: hold Alt.");
	props["hold_ms"] = ai_prop("integer", "action/key/mouse_button: how long to hold before releasing (default 100; 50 for mouse buttons). Movement needs long holds (500-2000).");
	props["hold_frames"] = ai_prop("integer", "action/key/mouse_button: hold for this many frames instead of hold_ms. Use it when the game runs slowly (low fps): the same number of frames moves the same distance.");
	props["pressed"] = ai_prop("boolean", "action/key/mouse_button: true presses and keeps it held (e.g. run while turning the camera), false releases it. Inputs still held are released at the end of the sequence.");
	props["relative"] = _number_array_prop("mouse_motion: [dx, dy] in pixels. Turns the camera in mouse-look games (~0.1-0.3 degrees per pixel in most games).");
	props["position"] = _number_array_prop("mouse_motion/mouse_button: [x, y] in viewport pixels (mouse_button defaults to the current cursor).");
	props["duration_ms"] = ai_prop("integer", "mouse_motion: spread the motion over this many ms (default 0: one event).");
	props["button"] = ai_enum_prop({ "left", "right", "middle", "wheel_up", "wheel_down", "wheel_left", "wheel_right" }, "mouse_button: which button (default left).");
	props["double_click"] = ai_prop("boolean", "mouse_button: send a double click.");
	props["ms"] = ai_prop("integer", "wait: milliseconds to wait.");
	props["frames"] = ai_prop("integer", "wait: frames to wait, instead of ms.");
	Dictionary step = AITool::make_property("object", "One input step.");
	step["properties"] = props;
	Array required;
	required.push_back("type");
	step["required"] = required;
	return step;
}

void ai_append_game_tools(Vector<Ref<AITool>> &r_tools) {
	{
		Dictionary props;
		props["max_size"] = ai_prop("integer", "Longest side of the image in pixels (default 1024, 64 to 4096).");
		props["format"] = ai_enum_prop({ "jpeg", "png" }, "jpeg (default, small) or png (exact pixels).");
		r_tools.push_back(AIFunctionTool::create("game_screenshot",
				"Captures what the running game shows right now (its root viewport, after the next drawn frame). Needs a game with a renderer: a game started with headless: true has none.",
				AITool::make_schema(props), AIRisk::READ, nullptr, &_game_screenshot));
	}
	{
		Dictionary props;
		Dictionary steps = AITool::make_property("array", "Steps played in order, one after the other, across frames. Examples: {\"type\":\"action\",\"action\":\"move_forward\",\"hold_ms\":800}, {\"type\":\"key\",\"key\":\"Space\"}, {\"type\":\"mouse_motion\",\"relative\":[200,0]}, {\"type\":\"mouse_button\",\"button\":\"left\",\"position\":[640,360]}, {\"type\":\"wait\",\"ms\":500}.");
		steps["items"] = _input_step_schema();
		props["steps"] = steps;
		r_tools.push_back(AIFunctionTool::create("game_input",
				"Plays input in the running game as if a player pressed it: Input Map actions, keys, mouse motion (camera look) and mouse buttons, held for the given durations. Answers when the whole sequence has been played, so the next screenshot or property read shows its effect. At most 200 steps and 60 s per call.",
				AITool::make_schema(props, { "steps" }), AIRisk::RUNTIME, nullptr, &_game_input));
	}
	{
		Dictionary props;
		props["root"] = ai_prop("string", "Node to start from: an absolute path such as \"/root/Main\" or a path relative to the current scene (default \"/root\").");
		props["depth"] = ai_prop("integer", "How many levels below root to list (default 3; 32 when filtering).");
		props["type"] = ai_prop("string", "Only nodes of this class or script class_name (e.g. \"CharacterBody3D\", \"Camera3D\", \"Player\").");
		props["name_contains"] = ai_prop("string", "Only nodes whose name contains this text (case-insensitive), e.g. \"player\".");
		props["max_nodes"] = ai_prop("integer", "Maximum number of nodes returned (default 300).");
		r_tools.push_back(AIFunctionTool::create("game_get_tree",
				"Lists the LIVE scene tree of the running game (not the edited scene): names, classes, script classes, global positions and absolute paths. Use type or name_contains to find the player, the camera or enemies.",
				AITool::make_schema(props), AIRisk::READ, nullptr, &_game_get_tree));
	}
	{
		Dictionary props;
		props["node_path"] = ai_prop("string", "Absolute path (\"/root/Main/Player\", from game_get_tree) or a path relative to the current scene.");
		props["properties"] = ai_array_prop("string", "Property names to read, including sub-properties such as \"position:y\" or script variables such as \"health\". Without it: a summary (global position, rotation, velocity, is_on_floor, visibility, script, children).");
		r_tools.push_back(AIFunctionTool::create("game_get_properties",
				"Reads properties of a node in the running game.",
				AITool::make_schema(props, { "node_path" }), AIRisk::READ, nullptr, &_game_get_properties));
	}
	{
		Dictionary props;
		props["node_path"] = ai_prop("string", "Absolute path (\"/root/Main/Player\") or a path relative to the current scene.");
		props["properties"] = ai_object_prop("{ property: value } with JSON values: numbers, strings, [x, y, z] for vectors, \"#rrggbb\" for colors, \"res://...\" for resources. Sub-properties such as \"position:y\" work.");
		r_tools.push_back(AIFunctionTool::create("game_set_properties",
				"Changes properties of a node in the running game only (teleport the player, give health, toggle debug flags). Nothing is saved: the scene files are unchanged. If one value is invalid, nothing changes.",
				AITool::make_schema(props, { "node_path", "properties" }), AIRisk::RUNTIME, nullptr, &_game_set_properties));
	}
	{
		Dictionary props;
		props["node_path"] = ai_prop("string", "Absolute path (\"/root/Main/Player\") or a path relative to the current scene; autoloads are \"/root/<Name>\".");
		props["method"] = ai_prop("string", "Method name, built-in or from the node's script.");
		props["args"] = AITool::make_property("array", "Arguments as JSON values, converted to the declared parameter types.");
		r_tools.push_back(AIFunctionTool::create("game_call_method",
				"Calls a method on a node in the running game and returns its result. Runs game code.",
				AITool::make_schema(props, { "node_path", "method" }), AIRisk::EXECUTE, nullptr, &_game_call_method));
	}
	r_tools.push_back(AIFunctionTool::create("game_status",
			"Tells whether a game is running and connected, and returns its fps, frame counters, current scene, pause state, window size, mouse mode, whether it can render screenshots, and its Input Map actions.",
			AITool::make_schema(Dictionary()), AIRisk::READ, nullptr, &_game_status));
	{
		Dictionary props;
		props["ms"] = ai_prop("integer", "Milliseconds of game time to let pass (up to 60000).");
		props["frames"] = ai_prop("integer", "Frames to let pass, instead of ms (up to 3600).");
		r_tools.push_back(AIFunctionTool::create("game_wait",
				"Lets the running game run for a while without input, then answers (to let an animation, a fall or a loading screen finish before looking).",
				AITool::make_schema(props), AIRisk::READ, nullptr, &_game_wait));
	}
	{
		Dictionary props;
		props["since_id"] = ai_prop("integer", "Only lines newer than this id (from a previous call's last_id).");
		props["limit"] = ai_prop("integer", "Maximum number of lines, newest kept (default 100).");
		props["errors_only"] = ai_prop("boolean", "Only errors and warnings.");
		r_tools.push_back(AIFunctionTool::create("game_get_output",
				"Returns what the running (or last) game printed: print() output, errors and warnings with file and line, and game start/stop markers.",
				AITool::make_schema(props), AIRisk::READ, &_game_get_output));
	}
}
