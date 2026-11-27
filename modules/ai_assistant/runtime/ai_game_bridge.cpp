/**************************************************************************/
/*  ai_game_bridge.cpp                                                    */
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

#include "ai_game_bridge.h"

#include "ai_runtime_variant.h"

#include "core/config/engine.h"
#include "core/debugger/engine_debugger.h"
#include "core/input/input.h"
#include "core/input/input_map.h"
#include "core/object/callable_mp.h"
#include "core/object/script_language.h"
#include "core/os/keyboard.h"
#include "core/os/os.h"
#include "scene/gui/control.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "servers/display/display_server.h"

#ifndef _2D_DISABLED
#include "scene/2d/node_2d.h"
#endif
#ifndef _3D_DISABLED
#include "scene/3d/node_3d.h"
#endif

static constexpr int MAX_TREE_NODES = 2000;
static constexpr int MAX_LISTED_CHILDREN = 30;
static constexpr int MAX_LISTED_ACTIONS = 100;
static constexpr int MAX_IMAGE_BYTES = 6 * 1024 * 1024; // The debugger refuses messages over 8 MiB.

static Dictionary _error(const String &p_message) {
	Dictionary d;
	d["ok"] = false;
	d["error"] = p_message;
	return d;
}

static bool _get_number(const Dictionary &p_dict, const String &p_key, double &r_value) {
	const Variant v = p_dict.get(p_key, Variant());
	if (v.get_type() == Variant::INT || v.get_type() == Variant::FLOAT) {
		r_value = v;
		return true;
	}
	return false;
}

// [x, y] or { "x": .., "y": .. }.
static bool _get_vector2(const Dictionary &p_dict, const String &p_key, Vector2 &r_value) {
	const Variant v = p_dict.get(p_key, Variant());
	if (v.get_type() == Variant::ARRAY) {
		const Array a = v;
		if (a.size() == 2 && a[0].is_num() && a[1].is_num()) {
			r_value = Vector2(a[0], a[1]);
			return true;
		}
	} else if (v.get_type() == Variant::DICTIONARY) {
		const Dictionary d = v;
		if (d.has("x") && d.has("y") && d["x"].is_num() && d["y"].is_num()) {
			r_value = Vector2(d["x"], d["y"]);
			return true;
		}
	} else if (v.get_type() == Variant::VECTOR2 || v.get_type() == Variant::VECTOR2I) {
		r_value = v;
		return true;
	}
	return false;
}

static PackedStringArray _game_actions() {
	PackedStringArray names;
	if (!InputMap::get_singleton()) {
		return names;
	}
	const TypedArray<StringName> actions = InputMap::get_singleton()->get_actions();
	for (int i = 0; i < actions.size(); i++) {
		const String name = actions[i];
		if (!name.begins_with("ui_") && !name.begins_with("spatial_editor/")) {
			names.push_back(name);
		}
	}
	names.sort();
	if (names.size() > MAX_LISTED_ACTIONS) {
		names.resize(MAX_LISTED_ACTIONS);
	}
	return names;
}

static String _list_actions() {
	const PackedStringArray names = _game_actions();
	if (names.is_empty()) {
		return "The game defines no input actions of its own (only ui_*); use key steps instead.";
	}
	return "Actions in this game: " + String(", ").join(names) + ".";
}

// AIGameInputPlayer

String AIGameInputPlayer::_held_key(const Step &p_step) {
	switch (p_step.type) {
		case STEP_ACTION:
			return "action:" + String(p_step.action);
		case STEP_KEY:
			return "key:" + itos(int64_t(p_step.keycode));
		case STEP_MOUSE_BUTTON:
			return "mouse:" + itos(int64_t(p_step.button));
		default:
			return String();
	}
}

String AIGameInputPlayer::parse(const Array &p_steps, bool p_check_actions) {
	steps.clear();
	held.clear();
	current = 0;
	step_started = false;
	finished = false;
	events_sent = 0;
	cursor_known = false;
	button_mask = MouseButtonMask::NONE;

	if (p_steps.is_empty()) {
		return "'steps' is empty: give at least one step.";
	}
	if (p_steps.size() > MAX_STEPS) {
		return vformat("Too many steps (%d, at most %d): split the sequence into several game_input calls.", p_steps.size(), MAX_STEPS);
	}
	uint64_t total = 0;
	for (int i = 0; i < p_steps.size(); i++) {
		if (p_steps[i].get_type() != Variant::DICTIONARY) {
			return vformat("Step %d is not an object.", i + 1);
		}
		const Dictionary d = p_steps[i];
		const String type = d.get("type", String());
		const String where = vformat("Step %d (%s)", i + 1, type);
		Step s;
		const Variant pressed = d.get("pressed", Variant());
		if (pressed.get_type() == Variant::BOOL) {
			s.mode = bool(pressed) ? PRESS_ONLY : RELEASE_ONLY;
		}
		double hold = -1.0;
		const bool has_hold = _get_number(d, "hold_ms", hold);
		if (has_hold && hold < 0) {
			return where + ": 'hold_ms' must be 0 or more.";
		}
		double hold_frames = 0;
		if (_get_number(d, "hold_frames", hold_frames) && type != "wait" && type != "mouse_motion") {
			if (hold_frames < 1) {
				return where + ": 'hold_frames' must be 1 or more.";
			}
			s.frames = MIN(int64_t(hold_frames), int64_t(3600));
		}

		if (type == "action") {
			s.type = STEP_ACTION;
			const String action = d.get("action", String());
			if (action.is_empty()) {
				return where + ": 'action' (the Input Map action name) is required.";
			}
			if (p_check_actions && InputMap::get_singleton() && !InputMap::get_singleton()->has_action(action)) {
				return vformat("%s: unknown input action '%s'. %s", where, action, _list_actions());
			}
			s.action = action;
			double strength = 1.0;
			_get_number(d, "strength", strength);
			s.strength = CLAMP(strength, 0.0, 1.0);
			s.duration_msec = has_hold ? uint64_t(hold) : 100;
		} else if (type == "key") {
			s.type = STEP_KEY;
			double code = 0;
			if (_get_number(d, "keycode", code)) {
				s.keycode = Key(int64_t(code)) & KeyModifierMask::CODE_MASK;
			} else {
				const String name = d.get("key", String());
				if (name.is_empty()) {
					return where + ": give 'key' (a name such as \"W\", \"Space\", \"Shift\", \"Escape\", \"Up\") or 'keycode'.";
				}
				const Key key = find_keycode(name);
				const Key code_only = key & KeyModifierMask::CODE_MASK;
				if (code_only == Key::NONE) {
					return vformat("%s: unknown key '%s'. Use names such as W, Space, Shift, Ctrl, Escape, Enter, Tab, Up, Down, Left, Right, F1.", where, name);
				}
				s.keycode = code_only;
				s.shift = (key & KeyModifierMask::SHIFT) != Key::NONE;
				s.ctrl = (key & KeyModifierMask::CTRL) != Key::NONE;
				s.alt = (key & KeyModifierMask::ALT) != Key::NONE;
				s.meta = (key & KeyModifierMask::META) != Key::NONE;
			}
			s.shift = s.shift || bool(d.get("shift", false));
			s.ctrl = s.ctrl || bool(d.get("ctrl", false));
			s.alt = s.alt || bool(d.get("alt", false));
			s.meta = s.meta || bool(d.get("meta", false));
			s.duration_msec = has_hold ? uint64_t(hold) : 100;
		} else if (type == "mouse_motion") {
			s.type = STEP_MOUSE_MOTION;
			if (d.has("relative")) {
				if (!_get_vector2(d, "relative", s.relative)) {
					return where + ": 'relative' must be [dx, dy] in pixels.";
				}
			} else if (d.has("position")) {
				if (!_get_vector2(d, "position", s.position)) {
					return where + ": 'position' must be [x, y] in viewport pixels.";
				}
				s.has_position = true;
			} else {
				return where + ": give 'relative' [dx, dy] (camera look) or 'position' [x, y].";
			}
			double duration = 0;
			if (!_get_number(d, "duration_ms", duration) && has_hold) {
				duration = hold;
			}
			s.duration_msec = uint64_t(MAX(0.0, duration));
			s.mode = PRESS_AND_RELEASE;
		} else if (type == "mouse_button") {
			s.type = STEP_MOUSE_BUTTON;
			const String button = String(d.get("button", "left")).to_lower();
			if (button == "left") {
				s.button = MouseButton::LEFT;
			} else if (button == "right") {
				s.button = MouseButton::RIGHT;
			} else if (button == "middle") {
				s.button = MouseButton::MIDDLE;
			} else if (button == "wheel_up") {
				s.button = MouseButton::WHEEL_UP;
			} else if (button == "wheel_down") {
				s.button = MouseButton::WHEEL_DOWN;
			} else if (button == "wheel_left") {
				s.button = MouseButton::WHEEL_LEFT;
			} else if (button == "wheel_right") {
				s.button = MouseButton::WHEEL_RIGHT;
			} else {
				return vformat("%s: unknown button '%s' (left, right, middle, wheel_up, wheel_down, wheel_left, wheel_right).", where, button);
			}
			if (d.has("position")) {
				if (!_get_vector2(d, "position", s.position)) {
					return where + ": 'position' must be [x, y] in viewport pixels.";
				}
				s.has_position = true;
			}
			s.double_click = bool(d.get("double_click", false));
			const bool wheel = s.button == MouseButton::WHEEL_UP || s.button == MouseButton::WHEEL_DOWN || s.button == MouseButton::WHEEL_LEFT || s.button == MouseButton::WHEEL_RIGHT;
			s.duration_msec = has_hold ? uint64_t(hold) : (wheel ? 0 : 50);
		} else if (type == "wait") {
			s.type = STEP_WAIT;
			s.mode = PRESS_AND_RELEASE;
			double ms = 0;
			double frames = 0;
			if (_get_number(d, "ms", ms) && ms >= 0) {
				s.duration_msec = uint64_t(ms);
			} else if (_get_number(d, "frames", frames) && frames >= 1) {
				s.frames = MIN(int64_t(frames), int64_t(3600));
			} else {
				return where + ": give 'ms' (milliseconds) or 'frames'.";
			}
		} else {
			return vformat("Step %d: unknown type '%s' (action, key, mouse_motion, mouse_button, wait).", i + 1, type);
		}
		if (s.mode != PRESS_AND_RELEASE && s.type != STEP_WAIT && s.type != STEP_MOUSE_MOTION) {
			s.duration_msec = has_hold ? uint64_t(hold) : 0; // Press or release only: no hold unless asked.
		}
		if (s.frames > 0) {
			s.duration_msec = 0;
		}
		if (s.duration_msec > MAX_STEP_MSEC) {
			return vformat("%s: %d ms is too long (at most %d ms per step).", where, s.duration_msec, MAX_STEP_MSEC);
		}
		total += s.duration_msec + uint64_t(s.frames) * 17;
		steps.push_back(s);
	}
	if (total > MAX_TOTAL_MSEC) {
		steps.clear();
		return vformat("The sequence lasts about %d ms; at most %d ms per call. Split it into several game_input calls.", total, MAX_TOTAL_MSEC);
	}
	return String();
}

uint64_t AIGameInputPlayer::get_total_duration_msec() const {
	uint64_t total = 0;
	for (const Step &s : steps) {
		total += s.duration_msec + uint64_t(s.frames) * 17;
	}
	return total;
}

Ref<InputEvent> AIGameInputPlayer::_make_button_event(const Step &p_step, bool p_pressed) {
	switch (p_step.type) {
		case STEP_ACTION: {
			Ref<InputEventAction> ev;
			ev.instantiate();
			ev->set_action(p_step.action);
			ev->set_pressed(p_pressed);
			ev->set_strength(p_pressed ? p_step.strength : 0.0f);
			return ev;
		}
		case STEP_KEY: {
			Ref<InputEventKey> ev;
			ev.instantiate();
			ev->set_keycode(p_step.keycode);
			ev->set_physical_keycode(p_step.keycode);
			ev->set_key_label(p_step.keycode);
			ev->set_pressed(p_pressed);
			ev->set_shift_pressed(p_step.shift);
			ev->set_ctrl_pressed(p_step.ctrl);
			ev->set_alt_pressed(p_step.alt);
			ev->set_meta_pressed(p_step.meta);
			const uint32_t code = uint32_t(p_step.keycode);
			if (p_pressed && !p_step.ctrl && !p_step.alt && !p_step.meta && code >= 32 && code < 127) {
				char32_t c = char32_t(code);
				if (c >= 'A' && c <= 'Z' && !p_step.shift) {
					c = c - 'A' + 'a';
				}
				ev->set_unicode(c);
			}
			return ev;
		}
		case STEP_MOUSE_BUTTON: {
			Ref<InputEventMouseButton> ev;
			ev.instantiate();
			const Vector2 pos = p_step.has_position ? p_step.position : cursor;
			cursor = pos;
			const bool wheel = p_step.button == MouseButton::WHEEL_UP || p_step.button == MouseButton::WHEEL_DOWN || p_step.button == MouseButton::WHEEL_LEFT || p_step.button == MouseButton::WHEEL_RIGHT;
			if (!wheel) {
				if (p_pressed) {
					button_mask.set_flag(mouse_button_to_mask(p_step.button));
				} else {
					button_mask.clear_flag(mouse_button_to_mask(p_step.button));
				}
			}
			ev->set_button_index(p_step.button);
			ev->set_pressed(p_pressed);
			ev->set_position(pos);
			ev->set_global_position(pos);
			ev->set_button_mask(button_mask);
			ev->set_factor(1.0);
			ev->set_double_click(p_pressed && p_step.double_click);
			return ev;
		}
		default:
			return Ref<InputEvent>();
	}
}

void AIGameInputPlayer::_emit_motion(const Step &p_step, const Vector2 &p_delta, Vector<Ref<InputEvent>> &r_events) {
	if (p_delta.is_zero_approx()) {
		return;
	}
	Ref<InputEventMouseMotion> ev;
	ev.instantiate();
	cursor += p_delta;
	const double seconds = p_step.duration_msec > 0 ? double(p_step.duration_msec) / 1000.0 : 1.0 / 60.0;
	const Vector2 velocity = p_step.relative / seconds;
	ev->set_relative(p_delta);
	ev->set_relative_screen_position(p_delta);
	ev->set_velocity(velocity);
	ev->set_screen_velocity(velocity);
	ev->set_position(cursor);
	ev->set_global_position(cursor);
	ev->set_button_mask(button_mask);
	motion_sent += p_delta;
	r_events.push_back(ev);
	events_sent++;
}

void AIGameInputPlayer::_start_step(Step &p_step, Vector<Ref<InputEvent>> &r_events) {
	step_started = true;
	step_ticks = 0;
	step_sent_button = false;
	motion_sent = Vector2();
	switch (p_step.type) {
		case STEP_ACTION:
		case STEP_KEY:
		case STEP_MOUSE_BUTTON: {
			const String key = _held_key(p_step);
			if (p_step.mode == RELEASE_ONLY) {
				for (uint32_t i = 0; i < held.size(); i++) {
					if (held[i].key == key) {
						held.remove_at(i);
						break;
					}
				}
				r_events.push_back(_make_button_event(p_step, false));
			} else {
				r_events.push_back(_make_button_event(p_step, true));
				if (p_step.mode == PRESS_ONLY) {
					bool already = false;
					for (const Held &h : held) {
						already = already || h.key == key;
					}
					if (!already) {
						held.push_back({ key, p_step });
					}
				}
			}
			events_sent++;
			step_sent_button = true;
		} break;
		case STEP_MOUSE_MOTION: {
			if (p_step.has_position) {
				p_step.relative = p_step.position - cursor;
			}
			if (p_step.duration_msec == 0) {
				_emit_motion(p_step, p_step.relative, r_events);
			}
		} break;
		case STEP_WAIT:
			break;
	}
}

void AIGameInputPlayer::_end_step(Step &p_step, Vector<Ref<InputEvent>> &r_events) {
	switch (p_step.type) {
		case STEP_ACTION:
		case STEP_KEY:
		case STEP_MOUSE_BUTTON:
			if (p_step.mode == PRESS_AND_RELEASE) {
				r_events.push_back(_make_button_event(p_step, false));
				events_sent++;
			}
			break;
		case STEP_MOUSE_MOTION:
			_emit_motion(p_step, p_step.relative - motion_sent, r_events);
			break;
		case STEP_WAIT:
			break;
	}
}

bool AIGameInputPlayer::tick(uint64_t p_now_msec, const Vector2 &p_mouse_position, Vector<Ref<InputEvent>> &r_events) {
	if (finished) {
		return true;
	}
	if (!cursor_known) {
		cursor = p_mouse_position;
		cursor_known = true;
	}
	while (current < steps.size()) {
		Step &s = steps[current];
		if (!step_started) {
			step_start_msec = p_now_msec;
			_start_step(s, r_events);
		} else {
			step_ticks++;
		}
		const uint64_t elapsed = p_now_msec >= step_start_msec ? p_now_msec - step_start_msec : 0;
		if (s.type == STEP_MOUSE_MOTION && s.duration_msec > 0 && elapsed < s.duration_msec) {
			const Vector2 target = s.relative * (double(elapsed) / double(s.duration_msec));
			_emit_motion(s, target - motion_sent, r_events);
		}
		// Frame counts (wait frames, hold_frames) do not depend on the frame rate; hold_ms and ms do.
		bool done = s.frames > 0 ? step_ticks >= s.frames : elapsed >= s.duration_msec;
		if (step_sent_button && step_ticks < 1) {
			done = false; // A press and the next button event never share a frame, so the game sees both.
		}
		if (!done) {
			return false;
		}
		_end_step(s, r_events);
		current++;
		step_started = false;
	}
	// Inputs pressed with "pressed": true and never released are released at the end of the sequence.
	for (Held &h : held) {
		r_events.push_back(_make_button_event(h.step, false));
		events_sent++;
	}
	held.clear();
	finished = true;
	return true;
}

// AIGameBridge

AIGameBridge *AIGameBridge::singleton = nullptr;

void AIGameBridge::initialize() {
	if (singleton || !EngineDebugger::is_active() || Engine::get_singleton()->is_editor_hint() || Engine::get_singleton()->is_project_manager_hint()) {
		return;
	}
	AIGameBridge *bridge = memnew(AIGameBridge);
	EngineDebugger::register_message_capture("ai", EngineDebugger::Capture(bridge, &AIGameBridge::_capture));
	bridge->capture_registered = true;
}

void AIGameBridge::finalize() {
	if (!singleton || !singleton->capture_registered) {
		return;
	}
	if (EngineDebugger::has_capture("ai")) {
		EngineDebugger::unregister_message_capture("ai");
	}
	memdelete(singleton);
}

Error AIGameBridge::_capture(void *p_user, const String &p_msg, const Array &p_args, bool &r_captured) {
	r_captured = true;
	AIGameBridge *self = static_cast<AIGameBridge *>(p_user);
	const Variant id = p_args.size() > 0 ? p_args[0] : Variant();
	const Dictionary args = (p_args.size() > 1 && p_args[1].get_type() == Variant::DICTIONARY) ? Dictionary(p_args[1]) : Dictionary();
	self->handle_command(p_msg, id, args);
	return OK;
}

void AIGameBridge::_reply(const Variant &p_id, const Dictionary &p_result) {
	Dictionary result = p_result;
	if (!result.has("ok")) {
		result["ok"] = true;
	}
	if (reply_sink.is_valid()) {
		reply_sink.call(p_id, result);
		return;
	}
	if (EngineDebugger::is_active()) {
		Array msg;
		msg.push_back(p_id);
		msg.push_back(result);
		EngineDebugger::get_singleton()->send_message("ai:reply", msg);
	}
}

void AIGameBridge::_hook_process() {
	// Tests drive poll() themselves.
	if (process_hooked || reply_sink.is_valid() || !SceneTree::get_singleton()) {
		return;
	}
	SceneTree::get_singleton()->connect(SNAME("process_frame"), callable_mp(this, &AIGameBridge::_on_process_frame));
	process_hooked = true;
}

void AIGameBridge::_on_process_frame() {
	poll(OS::get_singleton()->get_ticks_msec());
}

bool AIGameBridge::has_renderer() {
	return DisplayServer::get_singleton() && DisplayServer::get_singleton()->get_name() != "headless";
}

void AIGameBridge::handle_command(const String &p_command, const Variant &p_id, const Dictionary &p_args) {
	if (p_command == "status" || p_command == "ping") {
		_reply(p_id, cmd_status());
	} else if (p_command == "tree") {
		_reply(p_id, cmd_tree(p_args));
	} else if (p_command == "get") {
		_reply(p_id, cmd_get(p_args));
	} else if (p_command == "set") {
		_reply(p_id, cmd_set(p_args));
	} else if (p_command == "call") {
		_reply(p_id, cmd_call(p_args));
	} else if (p_command == "input") {
		const Variant steps = p_args.get("steps", Variant());
		if (steps.get_type() != Variant::ARRAY) {
			_reply(p_id, _error("'steps' must be an array of input steps."));
			return;
		}
		Job job;
		job.type = Job::JOB_INPUT;
		job.id = p_id;
		const String err = job.input.parse(steps);
		if (!err.is_empty()) {
			_reply(p_id, _error(err));
			return;
		}
		jobs.push_back(job);
		_hook_process();
	} else if (p_command == "wait") {
		Job job;
		job.type = Job::JOB_WAIT;
		job.id = p_id;
		double ms = 0;
		double frames = 0;
		if (_get_number(p_args, "frames", frames) && frames >= 1) {
			job.wait_frames = MIN(int64_t(frames), int64_t(3600));
		} else if (_get_number(p_args, "ms", ms) && ms >= 0) {
			job.wait_msec = uint64_t(MIN(ms, 60000.0));
		} else {
			_reply(p_id, _error("Give 'ms' (0 to 60000) or 'frames' (1 to 3600)."));
			return;
		}
		jobs.push_back(job);
		_hook_process();
	} else if (p_command == "screenshot") {
		if (!has_renderer()) {
			_reply(p_id, _error("The game runs without a renderer (headless), so there are no frames to capture. Run it with a window (game_run {headless: false}) to take screenshots; game_get_tree and game_get_properties still work."));
			return;
		}
		Job job;
		job.type = Job::JOB_SCREENSHOT;
		job.id = p_id;
		double max_size = 1024;
		_get_number(p_args, "max_size", max_size);
		job.max_size = CLAMP(int(max_size), 64, 4096);
		job.format = String(p_args.get("format", "jpeg")).to_lower();
		if (job.format != "png") {
			job.format = "jpeg";
		}
		jobs.push_back(job);
		_hook_process();
	} else {
		_reply(p_id, _error("Unknown game bridge command '" + p_command + "'. The editor and the game may be different versions."));
	}
}

void AIGameBridge::poll(uint64_t p_now_msec) {
	struct Reply {
		Variant id;
		Dictionary result;
	};
	LocalVector<Reply> replies;
	bool input_busy = false; // Input sequences run one after the other, in the order they arrived.
	for (List<Job>::Element *E = jobs.front(); E;) {
		List<Job>::Element *N = E->next();
		Job &job = E->get();
		if (job.type == Job::JOB_INPUT && input_busy) {
			E = N;
			continue;
		}
		if (!job.started) {
			job.started = true;
			job.start_msec = p_now_msec;
			job.start_process_frames = Engine::get_singleton()->get_process_frames();
			job.start_frames_drawn = Engine::get_singleton()->get_frames_drawn();
			job.ticks = 0;
		} else {
			job.ticks++;
		}
		const uint64_t elapsed = p_now_msec >= job.start_msec ? p_now_msec - job.start_msec : 0;
		bool done = false;
		Dictionary result;
		switch (job.type) {
			case Job::JOB_INPUT: {
				input_busy = true;
				Vector<Ref<InputEvent>> events;
				Input *input = Input::get_singleton();
				done = job.input.tick(p_now_msec, input ? input->get_mouse_position() : Vector2(), events);
				if (input) {
					for (const Ref<InputEvent> &ev : events) {
						input->parse_input_event(ev);
					}
				}
				if (done) {
					result["ok"] = true;
					result["steps"] = job.input.get_step_count();
					result["events"] = job.input.get_events_sent();
					result["duration_ms"] = elapsed;
					result["frames"] = job.ticks;
				}
			} break;
			case Job::JOB_WAIT: {
				done = job.wait_frames > 0 ? job.ticks >= job.wait_frames : elapsed >= job.wait_msec;
				if (done) {
					result["ok"] = true;
					result["waited_ms"] = elapsed;
					result["frames"] = job.ticks;
				}
			} break;
			case Job::JOB_SCREENSHOT: {
				// Wait until the renderer has presented a frame drawn after the request, or the capture shows
				// the clear color instead of the scene.
				if (job.ticks >= 1 && Engine::get_singleton()->get_frames_drawn() > job.start_frames_drawn) {
					result = _capture_screenshot(job);
					done = true;
				} else if (elapsed > SCREENSHOT_FRAME_TIMEOUT_MSEC) {
					result = _error(vformat("No frame was drawn within %d ms (the game window may be minimized, hidden or occluded, or the game is paused in the debugger).", SCREENSHOT_FRAME_TIMEOUT_MSEC));
					done = true;
				}
			} break;
		}
		if (done) {
			replies.push_back({ job.id, result });
			jobs.erase(E);
		}
		E = N;
	}
	for (const Reply &r : replies) {
		_reply(r.id, r.result);
	}
}

Dictionary AIGameBridge::_capture_screenshot(const Job &p_job) {
	SceneTree *tree = SceneTree::get_singleton();
	if (!tree || !tree->get_root()) {
		return _error("The game has no scene tree.");
	}
	const Ref<ViewportTexture> texture = tree->get_root()->get_texture();
	if (texture.is_null()) {
		return _error("The game's root viewport has no texture.");
	}
	const Ref<Image> image = texture->get_image();
	Dictionary result = encode_image(image, p_job.max_size, p_job.format);
	result["frame"] = Engine::get_singleton()->get_frames_drawn();
	return result;
}

Dictionary AIGameBridge::encode_image(const Ref<Image> &p_image, int p_max_size, const String &p_format) {
	if (p_image.is_null() || p_image->is_empty()) {
		return _error("The renderer returned an empty image.");
	}
	Ref<Image> img;
	img.instantiate();
	img->copy_internals_from(p_image);
	if (img->is_compressed()) {
		img->decompress();
	}
	img->clear_mipmaps();
	img->convert(Image::FORMAT_RGB8);
	const int w = img->get_width();
	const int h = img->get_height();
	const int max_size = MAX(1, p_max_size);
	if (MAX(w, h) > max_size) {
		const double scale = double(max_size) / MAX(w, h);
		img->resize(MAX(1, int(w * scale)), MAX(1, int(h * scale)), Image::INTERPOLATE_BILINEAR);
	}
	const bool png = p_format == "png";
	const Vector<uint8_t> bytes = png ? img->save_png_to_buffer() : img->save_jpg_to_buffer(0.8);
	if (bytes.is_empty()) {
		return _error(png ? "Could not encode the screenshot as PNG." : "Could not encode the screenshot as JPEG.");
	}
	if (bytes.size() > MAX_IMAGE_BYTES) {
		return _error(vformat("The screenshot is too large to send (%d bytes); ask for a smaller max_size or format \"jpeg\".", bytes.size()));
	}
	Dictionary d;
	d["ok"] = true;
	d["width"] = img->get_width();
	d["height"] = img->get_height();
	d["format"] = png ? "png" : "jpeg";
	d["media_type"] = png ? "image/png" : "image/jpeg";
	d["data"] = PackedByteArray(bytes);
	return d;
}

Node *AIGameBridge::find_node(const String &p_path, String &r_error) {
	SceneTree *tree = SceneTree::get_singleton();
	if (!tree || !tree->get_root()) {
		r_error = "The game has no scene tree.";
		return nullptr;
	}
	Window *root = tree->get_root();
	Node *scene = tree->get_current_scene();
	const String path = p_path.strip_edges();
	if (path.is_empty() || path == ".") {
		return scene ? scene : root;
	}
	if (path == "/root" || path == "/root/") {
		return root;
	}
	Node *node = nullptr;
	if (path.begins_with("/")) {
		node = root->get_node_or_null(NodePath(path));
	} else {
		if (scene) {
			node = scene->get_node_or_null(NodePath(path));
		}
		if (!node) {
			node = root->get_node_or_null(NodePath(path)); // Autoloads ("GameState") and "SceneName/Child".
		}
	}
	if (!node) {
		r_error = vformat("Node not found: '%s'. Use an absolute path from game_get_tree (such as '/root/%s/Player') or a path relative to the current scene.", p_path, scene ? String(scene->get_name()) : String("Main"));
	}
	return node;
}

static String _script_class(const Node *p_node) {
	const Ref<Script> script = p_node->get_script();
	return script.is_valid() ? String(script->get_global_name()) : String();
}

Dictionary AIGameBridge::describe_node(Node *p_node, bool p_detailed) {
	Dictionary d;
	ERR_FAIL_NULL_V(p_node, d);
	d["name"] = String(p_node->get_name());
	d["type"] = p_node->get_class();
	if (p_node->is_inside_tree()) {
		d["path"] = String(p_node->get_path());
	}
	const Ref<Script> script = p_node->get_script();
	if (script.is_valid()) {
		d["script"] = script->get_path();
		const String cls = _script_class(p_node);
		if (!cls.is_empty()) {
			d["script_class"] = cls;
		}
	}
	bool has_visible = false;
	bool visible = true;
#ifndef _3D_DISABLED
	if (Node3D *n3 = Object::cast_to<Node3D>(p_node)) {
		if (n3->is_inside_tree()) {
			d["global_position"] = ai_runtime_to_json(n3->get_global_position());
			if (p_detailed) {
				d["global_rotation_degrees"] = ai_runtime_to_json(n3->get_global_rotation_degrees());
			}
		}
		has_visible = true;
		visible = n3->is_visible();
	}
#endif
#ifndef _2D_DISABLED
	if (Node2D *n2 = Object::cast_to<Node2D>(p_node)) {
		if (n2->is_inside_tree()) {
			d["global_position"] = ai_runtime_to_json(n2->get_global_position());
			if (p_detailed) {
				d["global_rotation_degrees"] = ai_runtime_to_json(n2->get_global_rotation_degrees());
			}
		}
		has_visible = true;
		visible = n2->is_visible();
	}
#endif
	if (Control *c = Object::cast_to<Control>(p_node)) {
		if (c->is_inside_tree()) {
			d["global_position"] = ai_runtime_to_json(c->get_global_position());
		}
		d["size"] = ai_runtime_to_json(c->get_size());
		has_visible = true;
		visible = c->is_visible();
	}
	if (has_visible && (p_detailed || !visible)) {
		d["visible"] = visible;
	}
	if (!p_detailed) {
		return d;
	}
	if (CanvasItem *ci = Object::cast_to<CanvasItem>(p_node)) {
		d["visible_in_tree"] = ci->is_inside_tree() && ci->is_visible_in_tree();
	}
#ifndef _3D_DISABLED
	if (Node3D *n3 = Object::cast_to<Node3D>(p_node)) {
		d["visible_in_tree"] = n3->is_inside_tree() && n3->is_visible_in_tree();
	}
#endif
	// Bodies: CharacterBody velocity, RigidBody linear/angular velocity, floor contact.
	static const char *motion_props[] = { "velocity", "linear_velocity", "angular_velocity" };
	for (const char *prop : motion_props) {
		bool valid = false;
		const Variant v = p_node->get(prop, &valid);
		if (valid && (v.get_type() == Variant::VECTOR3 || v.get_type() == Variant::VECTOR2 || v.get_type() == Variant::FLOAT)) {
			d[prop] = ai_runtime_to_json(v);
			if (String(prop) == "velocity" && v.get_type() != Variant::FLOAT) {
				d["speed"] = ai_runtime_to_json(v.get_type() == Variant::VECTOR3 ? double(Vector3(v).length()) : double(Vector2(v).length()));
			}
		}
	}
	if (p_node->is_inside_tree() && p_node->has_method("is_on_floor")) {
		d["is_on_floor"] = p_node->call("is_on_floor");
	}
	static const char *process_modes[] = { "inherit", "pausable", "when_paused", "always", "disabled" };
	const int process_mode = int(p_node->get_process_mode());
	d["process_mode"] = (process_mode >= 0 && process_mode < 5) ? String(process_modes[process_mode]) : itos(process_mode);
	if (p_node->is_inside_tree()) {
		// False while the game keeps the node disabled (loading screens) or paused: input will not move it yet.
		d["can_process"] = p_node->can_process();
	}
	List<Node::GroupInfo> groups;
	p_node->get_groups(&groups);
	Array group_names;
	for (const Node::GroupInfo &g : groups) {
		if (!String(g.name).begins_with("_")) {
			group_names.push_back(String(g.name));
		}
	}
	if (!group_names.is_empty()) {
		d["groups"] = group_names;
	}
	const int child_count = p_node->get_child_count(false);
	d["child_count"] = child_count;
	Array children;
	for (int i = 0; i < MIN(child_count, MAX_LISTED_CHILDREN); i++) {
		children.push_back(String(p_node->get_child(i, false)->get_name()));
	}
	if (!children.is_empty()) {
		d["children"] = children;
	}
	return d;
}

Dictionary AIGameBridge::cmd_status() {
	Dictionary d;
	d["ok"] = true;
	d["bridge_version"] = PROTOCOL_VERSION;
	Engine *engine = Engine::get_singleton();
	d["fps"] = engine->get_frames_per_second();
	d["frames_drawn"] = engine->get_frames_drawn();
	d["process_frames"] = engine->get_process_frames();
	d["physics_frames"] = engine->get_physics_frames();
	d["time_scale"] = engine->get_time_scale();
	d["ticks_msec"] = OS::get_singleton()->get_ticks_msec();
	d["has_renderer"] = has_renderer();
	d["display_driver"] = DisplayServer::get_singleton() ? DisplayServer::get_singleton()->get_name() : String();
	SceneTree *tree = SceneTree::get_singleton();
	if (tree) {
		d["paused"] = tree->is_paused();
		if (Node *scene = tree->get_current_scene()) {
			Dictionary s;
			s["file"] = scene->get_scene_file_path();
			s["path"] = String(scene->get_path());
			s["type"] = scene->get_class();
			d["current_scene"] = s;
		}
		if (Window *root = tree->get_root()) {
			d["window_size"] = ai_runtime_to_json(Vector2(root->get_visible_rect().size));
		}
	}
	if (Input *input = Input::get_singleton()) {
		static const char *mouse_modes[] = { "visible", "hidden", "captured", "confined", "confined_hidden" };
		const int mode = int(input->get_mouse_mode());
		d["mouse_mode"] = (mode >= 0 && mode < 5) ? String(mouse_modes[mode]) : itos(mode);
		d["mouse_position"] = ai_runtime_to_json(input->get_mouse_position());
	}
	d["actions"] = _game_actions();
	return d;
}

struct AITreeWalk {
	String type;
	String name_contains;
	bool filtered = false;
	int max_depth = 3;
	int max_nodes = 300;
	Array nodes;
	String text;
	bool truncated = false;
};

static bool _type_matches(Node *p_node, const String &p_type) {
	if (p_node->is_class(p_type)) {
		return true;
	}
	for (Ref<Script> s = p_node->get_script(); s.is_valid(); s = s->get_base_script()) {
		if (String(s->get_global_name()) == p_type) {
			return true;
		}
	}
	return false;
}

static void _walk_tree(Node *p_node, int p_depth, AITreeWalk &r_walk) {
	if (r_walk.nodes.size() >= r_walk.max_nodes) {
		r_walk.truncated = true;
		return;
	}
	const bool match = !r_walk.filtered ||
			((r_walk.type.is_empty() || _type_matches(p_node, r_walk.type)) &&
					(r_walk.name_contains.is_empty() || String(p_node->get_name()).to_lower().contains(r_walk.name_contains)));
	const int child_count = p_node->get_child_count(false);
	if (match) {
		Dictionary e = AIGameBridge::describe_node(p_node, false);
		e["depth"] = p_depth;
		e["child_count"] = child_count;
		r_walk.nodes.push_back(e);
		String line = r_walk.filtered ? String(e.get("path", "")) : String("  ").repeat(p_depth) + String(p_node->get_name());
		line += " (" + p_node->get_class();
		const String cls = _script_class(p_node);
		if (!cls.is_empty()) {
			line += ", " + cls;
		}
		line += ")";
		if (e.has("global_position")) {
			line += " at " + String(Variant(e["global_position"]));
		}
		if (e.has("visible")) {
			line += " hidden";
		}
		if (p_depth >= r_walk.max_depth && child_count > 0) {
			line += vformat(" +%d children", child_count);
		}
		r_walk.text += line + "\n";
	}
	if (p_depth >= r_walk.max_depth) {
		return;
	}
	for (int i = 0; i < child_count; i++) {
		_walk_tree(p_node->get_child(i, false), p_depth + 1, r_walk);
	}
}

Dictionary AIGameBridge::cmd_tree(const Dictionary &p_args) {
	String err;
	Node *root = find_node(p_args.get("root", "/root"), err);
	if (!root) {
		return _error(err);
	}
	AITreeWalk walk;
	walk.type = String(p_args.get("type", String())).strip_edges();
	walk.name_contains = String(p_args.get("name_contains", String())).strip_edges().to_lower();
	walk.filtered = !walk.type.is_empty() || !walk.name_contains.is_empty();
	double depth = walk.filtered ? 32 : 3;
	_get_number(p_args, "depth", depth);
	walk.max_depth = CLAMP(int(depth), 0, 64);
	double max_nodes = 300;
	_get_number(p_args, "max_nodes", max_nodes);
	walk.max_nodes = CLAMP(int(max_nodes), 1, MAX_TREE_NODES);
	_walk_tree(root, 0, walk);
	Dictionary d;
	d["ok"] = true;
	d["root"] = root->is_inside_tree() ? String(root->get_path()) : String(root->get_name());
	d["nodes"] = walk.nodes;
	d["count"] = walk.nodes.size();
	d["truncated"] = walk.truncated;
	d["text"] = walk.text;
	return d;
}

static Array _string_list(const Variant &p_value) {
	Array ret;
	if (p_value.get_type() == Variant::STRING) {
		ret.push_back(p_value);
	} else if (p_value.get_type() == Variant::ARRAY || p_value.get_type() == Variant::PACKED_STRING_ARRAY) {
		const Array arr = p_value;
		for (const Variant &v : arr) {
			ret.push_back(String(v));
		}
	}
	return ret;
}

Dictionary AIGameBridge::cmd_get(const Dictionary &p_args) {
	String err;
	Node *node = find_node(p_args.get("node_path", String()), err);
	if (!node) {
		return _error(err);
	}
	Dictionary d;
	d["ok"] = true;
	d["node"] = describe_node(node, true);
	const Array names = _string_list(p_args.get("properties", Variant()));
	if (!names.is_empty()) {
		Dictionary values;
		Array missing;
		for (const Variant &v : names) {
			const String name = v;
			bool valid = false;
			const Variant value = node->get_indexed(NodePath(name).get_as_property_path().get_subnames(), &valid);
			if (valid) {
				values[name] = ai_runtime_to_json(value);
			} else {
				missing.push_back(name);
			}
		}
		d["properties"] = values;
		if (!missing.is_empty()) {
			d["missing"] = missing;
		}
	}
	return d;
}

Dictionary AIGameBridge::cmd_set(const Dictionary &p_args) {
	String err;
	Node *node = find_node(p_args.get("node_path", String()), err);
	if (!node) {
		return _error(err);
	}
	const Variant props_v = p_args.get("properties", Variant());
	if (props_v.get_type() != Variant::DICTIONARY || Dictionary(props_v).is_empty()) {
		return _error("'properties' must be a non-empty object of { property: value }.");
	}
	const Dictionary props = props_v;
	// Convert everything first: one bad value changes nothing.
	Vector<String> names;
	Vector<Variant> values;
	Vector<String> problems;
	for (const KeyValue<Variant, Variant> &E : props) {
		const String name = E.key;
		Variant value;
		const String problem = ai_runtime_json_to_property(node, name, E.value, value);
		if (!problem.is_empty()) {
			problems.push_back(name + ": " + problem);
			continue;
		}
		names.push_back(name);
		values.push_back(value);
	}
	if (!problems.is_empty()) {
		return _error("Nothing was changed. " + String("; ").join(problems) + ".");
	}
	Dictionary changed;
	for (int i = 0; i < names.size(); i++) {
		const Vector<StringName> path = NodePath(names[i]).get_as_property_path().get_subnames();
		bool valid = false;
		node->set_indexed(path, values[i], &valid);
		bool read_valid = false;
		const Variant now = node->get_indexed(path, &read_valid);
		changed[names[i]] = (valid && read_valid) ? ai_runtime_to_json(now) : Variant("<not set>");
	}
	Dictionary d;
	d["ok"] = true;
	d["node"] = String(node->get_path());
	d["properties"] = changed;
	return d;
}

Dictionary AIGameBridge::cmd_call(const Dictionary &p_args) {
	String err;
	Node *node = find_node(p_args.get("node_path", String()), err);
	if (!node) {
		return _error(err);
	}
	const String method = String(p_args.get("method", String())).strip_edges();
	if (method.is_empty()) {
		return _error("'method' is required.");
	}
	if (!node->has_method(method)) {
		return _error(vformat("%s (%s) has no method '%s'.", String(node->get_name()), node->get_class(), method));
	}
	const Variant args_v = p_args.get("args", Array());
	if (args_v.get_type() != Variant::ARRAY && args_v.get_type() != Variant::NIL) {
		return _error("'args' must be an array.");
	}
	const Array json_args = args_v.get_type() == Variant::ARRAY ? Array(args_v) : Array();
	// Convert arguments to the declared parameter types when the method declares them.
	const MethodInfo *info = nullptr;
	List<MethodInfo> methods;
	node->get_method_list(&methods);
	for (const MethodInfo &mi : methods) {
		if (mi.name == StringName(method)) {
			info = &mi;
			break;
		}
	}
	Vector<Variant> args;
	for (int i = 0; i < json_args.size(); i++) {
		Variant value = json_args[i];
		if (info && i < info->arguments.size()) {
			const PropertyInfo &pi = info->arguments[i];
			const String problem = ai_runtime_from_json(json_args[i], pi.type, pi.hint, pi.hint_string, value);
			if (!problem.is_empty()) {
				return _error(vformat("Argument %d (%s): %s.", i + 1, pi.name, problem));
			}
		}
		args.push_back(value);
	}
	Vector<const Variant *> argptrs;
	for (int i = 0; i < args.size(); i++) {
		argptrs.push_back(&args[i]);
	}
	Callable::CallError ce;
	const Variant ret = node->callp(method, argptrs.ptrw(), argptrs.size(), ce);
	if (ce.error != Callable::CallError::CALL_OK) {
		return _error("Call failed: " + Variant::get_call_error_text(node, method, argptrs.ptrw(), argptrs.size(), ce));
	}
	Dictionary d;
	d["ok"] = true;
	d["node"] = String(node->get_path());
	d["method"] = method;
	d["result"] = ai_runtime_to_json(ret);
	return d;
}

AIGameBridge::AIGameBridge() {
	if (!singleton) {
		singleton = this;
	}
}

AIGameBridge::~AIGameBridge() {
	if (process_hooked && SceneTree::get_singleton()) {
		const Callable cb = callable_mp(this, &AIGameBridge::_on_process_frame);
		if (SceneTree::get_singleton()->is_connected(SNAME("process_frame"), cb)) {
			SceneTree::get_singleton()->disconnect(SNAME("process_frame"), cb);
		}
	}
	if (singleton == this) {
		singleton = nullptr;
	}
}
