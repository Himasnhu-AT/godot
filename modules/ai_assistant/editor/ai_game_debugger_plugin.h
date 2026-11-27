/**************************************************************************/
/*  ai_game_debugger_plugin.h                                             */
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

// Editor side of the game bridge (runtime/ai_game_bridge.h). AIGameRequestRouter matches requests sent to the
// running game with its "ai:reply" messages, times them out, and keeps the game's output for game_get_output.
// AIGameDebuggerPlugin connects the router to the editor's remote debugger sessions. The game_* tools
// (editor/tools/game_tools.cpp) use the router through AIGameRequestRouter::get_singleton().

#include "core/object/object.h"
#include "core/templates/hash_map.h"
#include "core/templates/list.h"
#include "editor/debugger/editor_debugger_plugin.h"

class EditorPlugin;

// How the router reaches the game. The debugger plugin implements it; tests use a fake.
class AIGameTransport {
public:
	// Index of the debugger session of the running game, or -1 when no game is connected.
	virtual int get_active_session() const = 0;
	virtual void send(int p_session, const String &p_message, const Array &p_data) = 0;
	virtual ~AIGameTransport() {}
};

class AIGameRequestRouter : public Object {
	GDCLASS(AIGameRequestRouter, Object);

	static AIGameRequestRouter *singleton;

	struct Request {
		uint64_t id = 0;
		int session = -1;
		String command;
		uint64_t deadline_msec = 0;
		uint64_t timeout_msec = 0;
		Callable on_reply;
	};

	struct ReadyWaiter {
		uint64_t id = 0;
		uint64_t deadline_msec = 0;
		uint64_t timeout_msec = 0;
		Callable on_done;
		bool ping_in_flight = false;
		bool saw_session = false;
		bool finished = false;
		Dictionary status;
	};

	struct OutputLine {
		uint64_t id = 0;
		int session = -1;
		String type;
		String text;
		uint64_t ticks_msec = 0;
	};

	AIGameTransport *transport = nullptr;
	HashMap<uint64_t, Request> pending;
	uint64_t next_request_id = 1;
	List<ReadyWaiter> ready_waiters;
	uint64_t next_waiter_id = 1;
	List<OutputLine> output;
	uint64_t next_output_id = 1;
	int output_capacity = 2000;

	void _on_ready_ping(const Dictionary &p_result, uint64_t p_waiter_id);

public:
	static constexpr uint64_t DEFAULT_TIMEOUT_MSEC = 10000;
	static constexpr uint64_t READY_PING_TIMEOUT_MSEC = 3000;

	static AIGameRequestRouter *get_singleton() { return singleton; }

	void set_transport(AIGameTransport *p_transport) { transport = p_transport; }
	bool has_game() const;

	// Sends "ai:<p_command>" [id, p_args] to the running game. p_on_reply(result: Dictionary) is called exactly once,
	// on the main thread: with the game's reply ({ ok: true, ... } or { ok: false, error }), or with { ok: false, error }
	// when no game runs (immediately), the game stops, or p_timeout_msec passes. Returns the request id (0 when no
	// game runs).
	uint64_t request(const String &p_command, const Dictionary &p_args, uint64_t p_timeout_msec, const Callable &p_on_reply, uint64_t p_now_msec);
	// Calls p_on_done({ ok, status | error }) once a game is connected and its bridge answered a status ping, or when
	// p_timeout_msec passes.
	void wait_ready(uint64_t p_timeout_msec, const Callable &p_on_done, uint64_t p_now_msec);

	// Debugger events.
	void on_reply(int p_session, const Variant &p_id, const Dictionary &p_result);
	void on_session_started(int p_session, uint64_t p_now_msec);
	void on_session_stopped(int p_session, uint64_t p_now_msec);
	// Times out requests and drives ready waiters. Called every editor frame.
	void poll(uint64_t p_now_msec);
	int get_pending_count() const { return pending.size(); }

	// Output of the game (print, push_error, runtime errors). p_type: log, log_rich, error, warning, editor, session.
	void push_output(int p_session, const String &p_type, const String &p_text, uint64_t p_now_msec);
	// Lines with id > p_since_id, oldest first, at most p_limit (the newest ones).
	Array get_output(uint64_t p_since_id, int p_limit) const;
	uint64_t get_last_output_id() const { return next_output_id - 1; }
	void set_output_capacity(int p_capacity);
	// One output line for a runtime_error of ScriptEditorDebugger: "message (file:line)", preferring the script frame.
	static String format_runtime_error(const Dictionary &p_error);

	AIGameRequestRouter();
	~AIGameRequestRouter();
};

class AIGameDebuggerPlugin : public EditorDebuggerPlugin {
	GDCLASS(AIGameDebuggerPlugin, EditorDebuggerPlugin);

	class Transport : public AIGameTransport {
	public:
		AIGameDebuggerPlugin *plugin = nullptr;
		virtual int get_active_session() const override;
		virtual void send(int p_session, const String &p_message, const Array &p_data) override;
	};

	AIGameRequestRouter *router = nullptr;
	Transport transport;

	void _session_started(int p_session);
	void _session_stopped(int p_session);
	void _on_output(const String &p_message, int p_level, int p_session);
	void _on_runtime_error(const Dictionary &p_error, int p_session);

public:
	virtual void setup_session(int p_session) override;
	virtual bool has_capture(const String &p_capture) const override;
	virtual bool capture(const String &p_message, const Array &p_data, int p_session) override;

	void poll();

	AIGameDebuggerPlugin();
	~AIGameDebuggerPlugin();
};

// Called by AIAssistantPlugin: adds the debugger plugin to the editor, polls it, removes it.
void ai_game_debugger_start(EditorPlugin *p_plugin);
void ai_game_debugger_poll();
void ai_game_debugger_stop(EditorPlugin *p_plugin);
