/**************************************************************************/
/*  ai_game_bridge.h                                                      */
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

// Runs INSIDE the game process started from the editor, when the remote debugger is active. It registers the
// "ai" EngineDebugger message capture and answers the editor's "ai:<command>" [request_id, args] messages with
// "ai:reply" [request_id, result]. Every result is a Dictionary with "ok" (bool) and, when ok is false, "error".
//
// Commands: status, tree, get, set, call, input, wait, screenshot. input, wait and screenshot span several frames
// (driven by SceneTree::process_frame) and reply when they are done. See docs/PLAYTESTING.md.

#include "core/input/input_event.h"
#include "core/io/image.h"
#include "core/object/object.h"
#include "core/templates/list.h"
#include "core/templates/local_vector.h"

class Node;

// Plays a list of input steps (as sent by game_input) over several frames. Pure logic: tick() returns the
// events to inject, so it can be tested without a running game.
class AIGameInputPlayer {
public:
	enum StepType {
		STEP_ACTION,
		STEP_KEY,
		STEP_MOUSE_MOTION,
		STEP_MOUSE_BUTTON,
		STEP_WAIT,
	};

	enum PressMode {
		PRESS_AND_RELEASE, // Press, hold for hold_ms, release.
		PRESS_ONLY, // "pressed": true. Stays held until a release step or the end of the sequence.
		RELEASE_ONLY, // "pressed": false.
	};

	struct Step {
		StepType type = STEP_WAIT;
		PressMode mode = PRESS_AND_RELEASE;
		uint64_t duration_msec = 0; // hold_ms, ms, or duration_ms of a mouse motion.
		int64_t frames = 0; // STEP_WAIT by frames, or hold_frames of a press: counted in frames instead of ms.
		StringName action;
		float strength = 1.0;
		Key keycode = Key::NONE;
		bool shift = false;
		bool ctrl = false;
		bool alt = false;
		bool meta = false;
		MouseButton button = MouseButton::LEFT;
		bool double_click = false;
		bool has_position = false;
		Vector2 position;
		Vector2 relative;
	};

	static constexpr int MAX_STEPS = 200;
	static constexpr uint64_t MAX_STEP_MSEC = 30000;
	static constexpr uint64_t MAX_TOTAL_MSEC = 60000;

private:
	LocalVector<Step> steps;
	uint32_t current = 0;
	bool step_started = false;
	uint64_t step_start_msec = 0;
	int64_t step_ticks = 0;
	bool step_sent_button = false;
	Vector2 motion_sent;
	bool cursor_known = false;
	Vector2 cursor;
	BitField<MouseButtonMask> button_mask = MouseButtonMask::NONE;
	struct Held {
		String key;
		Step step;
	};
	LocalVector<Held> held; // PRESS_ONLY inputs still down.
	bool finished = false;
	int events_sent = 0;

	static String _held_key(const Step &p_step);
	Ref<InputEvent> _make_button_event(const Step &p_step, bool p_pressed);
	void _start_step(Step &p_step, Vector<Ref<InputEvent>> &r_events);
	void _end_step(Step &p_step, Vector<Ref<InputEvent>> &r_events);
	void _emit_motion(const Step &p_step, const Vector2 &p_delta, Vector<Ref<InputEvent>> &r_events);

public:
	// Validates and stores p_steps. Returns an empty string on success, otherwise a message for the model.
	// p_check_actions refuses action names that are not in the InputMap.
	String parse(const Array &p_steps, bool p_check_actions = true);
	// Advances the sequence to p_now_msec (one call per frame). Appends the events to inject to r_events. Returns
	// true once the sequence is complete (PRESS_ONLY inputs still held are released then).
	bool tick(uint64_t p_now_msec, const Vector2 &p_mouse_position, Vector<Ref<InputEvent>> &r_events);
	bool is_finished() const { return finished; }
	int get_step_count() const { return steps.size(); }
	int get_events_sent() const { return events_sent; }
	uint64_t get_total_duration_msec() const;
};

class AIGameBridge : public Object {
	GDCLASS(AIGameBridge, Object);

	static AIGameBridge *singleton;

	struct Job {
		enum Type {
			JOB_INPUT,
			JOB_WAIT,
			JOB_SCREENSHOT,
		};
		Type type = JOB_WAIT;
		Variant id;
		bool started = false;
		uint64_t start_msec = 0;
		uint64_t start_process_frames = 0;
		uint64_t start_frames_drawn = 0;
		int64_t ticks = 0;
		uint64_t wait_msec = 0;
		int64_t wait_frames = 0;
		int max_size = 1024;
		String format;
		AIGameInputPlayer input;
	};

	List<Job> jobs;
	Callable reply_sink;
	bool process_hooked = false;
	bool capture_registered = false;

	static Error _capture(void *p_user, const String &p_msg, const Array &p_args, bool &r_captured);
	void _reply(const Variant &p_id, const Dictionary &p_result);
	void _hook_process();
	void _on_process_frame();
	Dictionary _capture_screenshot(const Job &p_job);

public:
	static constexpr int PROTOCOL_VERSION = 1;
	static constexpr uint64_t SCREENSHOT_FRAME_TIMEOUT_MSEC = 3000;

	static AIGameBridge *get_singleton() { return singleton; }

	// Creates the bridge in a game started with the remote debugger (not in the editor itself). Called at
	// MODULE_INITIALIZATION_LEVEL_SCENE.
	static void initialize();
	static void finalize();

	// Handles one request. Replies now, or from poll() for commands that span frames.
	void handle_command(const String &p_command, const Variant &p_id, const Dictionary &p_args);
	// Advances multi-frame commands. Called on every process frame with the current time.
	void poll(uint64_t p_now_msec);
	int get_pending_jobs() const { return jobs.size(); }

	// Tests: replies go to p_sink(id, result) instead of the debugger.
	void set_reply_sink(const Callable &p_sink) { reply_sink = p_sink; }

	// Command handlers (main thread). Public for tests.
	static Node *find_node(const String &p_path, String &r_error);
	static Dictionary describe_node(Node *p_node, bool p_detailed);
	static Dictionary cmd_status();
	static Dictionary cmd_tree(const Dictionary &p_args);
	static Dictionary cmd_get(const Dictionary &p_args);
	static Dictionary cmd_set(const Dictionary &p_args);
	static Dictionary cmd_call(const Dictionary &p_args);
	// Downscales p_image to p_max_size and encodes it ("jpeg" or "png"): { ok, width, height, media_type, data }.
	static Dictionary encode_image(const Ref<Image> &p_image, int p_max_size, const String &p_format);
	static bool has_renderer();

	AIGameBridge();
	~AIGameBridge();
};
