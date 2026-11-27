/**************************************************************************/
/*  ai_game_debugger_plugin.cpp                                           */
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

#include "ai_game_debugger_plugin.h"

#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "editor/debugger/editor_debugger_node.h"
#include "editor/debugger/script_editor_debugger.h"
#include "editor/editor_log.h"
#include "editor/plugins/editor_plugin.h"

static Dictionary _router_error(const String &p_message) {
	Dictionary d;
	d["ok"] = false;
	d["error"] = p_message;
	return d;
}

// AIGameRequestRouter

AIGameRequestRouter *AIGameRequestRouter::singleton = nullptr;

bool AIGameRequestRouter::has_game() const {
	return transport && transport->get_active_session() >= 0;
}

uint64_t AIGameRequestRouter::request(const String &p_command, const Dictionary &p_args, uint64_t p_timeout_msec, const Callable &p_on_reply, uint64_t p_now_msec) {
	const int session = transport ? transport->get_active_session() : -1;
	if (session < 0) {
		p_on_reply.call(_router_error("No game is running. Start it with game_run {\"wait_ready\": true}, then try again."));
		return 0;
	}
	Request r;
	r.id = next_request_id++;
	r.session = session;
	r.command = p_command;
	r.timeout_msec = p_timeout_msec;
	r.deadline_msec = p_now_msec + p_timeout_msec;
	r.on_reply = p_on_reply;
	pending.insert(r.id, r);
	Array data;
	data.push_back(r.id);
	data.push_back(p_args);
	transport->send(session, "ai:" + p_command, data);
	return r.id;
}

void AIGameRequestRouter::on_reply(int p_session, const Variant &p_id, const Dictionary &p_result) {
	if (p_id.get_type() != Variant::INT) {
		return;
	}
	const uint64_t id = uint64_t(int64_t(p_id));
	const Request *r = pending.getptr(id);
	if (!r || r->session != p_session) {
		return; // Late reply of a request that already timed out, or a reply from another game instance.
	}
	const Callable cb = r->on_reply;
	pending.erase(id);
	cb.call(p_result);
}

void AIGameRequestRouter::on_session_started(int p_session, uint64_t p_now_msec) {
	push_output(p_session, "session", "--- Game started ---", p_now_msec);
}

void AIGameRequestRouter::on_session_stopped(int p_session, uint64_t p_now_msec) {
	push_output(p_session, "session", "--- Game stopped ---", p_now_msec);
	LocalVector<Request> stopped;
	for (const KeyValue<uint64_t, Request> &E : pending) {
		if (E.value.session == p_session) {
			stopped.push_back(E.value);
		}
	}
	for (const Request &r : stopped) {
		pending.erase(r.id);
	}
	for (const Request &r : stopped) {
		r.on_reply.call(_router_error(vformat("The game stopped before answering '%s'. Check game_get_output for errors.", r.command)));
	}
}

void AIGameRequestRouter::wait_ready(uint64_t p_timeout_msec, const Callable &p_on_done, uint64_t p_now_msec) {
	ReadyWaiter w;
	w.id = next_waiter_id++;
	w.timeout_msec = p_timeout_msec;
	w.deadline_msec = p_now_msec + p_timeout_msec;
	w.on_done = p_on_done;
	ready_waiters.push_back(w);
}

void AIGameRequestRouter::_on_ready_ping(const Dictionary &p_result, uint64_t p_waiter_id) {
	for (ReadyWaiter &w : ready_waiters) {
		if (w.id != p_waiter_id) {
			continue;
		}
		w.ping_in_flight = false;
		if (w.finished) {
			return;
		}
		// The debugger connects before the main scene is loaded: ready means the scene is there (or, for a game
		// that never sets one, that it has been running for a couple of seconds).
		const bool loaded = p_result.has("current_scene") || int64_t(p_result.get("process_frames", 0)) >= 120;
		if (bool(p_result.get("ok", false)) && loaded) {
			w.finished = true;
			Dictionary d;
			d["ok"] = true;
			d["status"] = p_result;
			w.on_done.call(d);
		}
		// Otherwise poll() pings again until the deadline.
		return;
	}
}

void AIGameRequestRouter::poll(uint64_t p_now_msec) {
	LocalVector<Request> expired;
	for (const KeyValue<uint64_t, Request> &E : pending) {
		if (p_now_msec >= E.value.deadline_msec) {
			expired.push_back(E.value);
		}
	}
	for (const Request &r : expired) {
		pending.erase(r.id);
	}
	for (const Request &r : expired) {
		r.on_reply.call(_router_error(vformat("The game did not answer '%s' within %.1f s. It may be paused at a breakpoint, frozen or still loading; check game_status and game_get_output.", r.command, r.timeout_msec / 1000.0)));
	}

	if (ready_waiters.is_empty()) {
		return;
	}
	const int session = transport ? transport->get_active_session() : -1;
	struct Done {
		Callable cb;
		Dictionary result;
	};
	LocalVector<Done> done;
	for (List<ReadyWaiter>::Element *E = ready_waiters.front(); E;) {
		List<ReadyWaiter>::Element *N = E->next();
		ReadyWaiter &w = E->get();
		if (!w.finished) {
			if (session >= 0) {
				w.saw_session = true;
				if (!w.ping_in_flight) {
					w.ping_in_flight = true;
					request("status", Dictionary(), READY_PING_TIMEOUT_MSEC, callable_mp(this, &AIGameRequestRouter::_on_ready_ping).bind(w.id), p_now_msec);
				}
			} else if (w.saw_session) {
				w.finished = true;
				done.push_back({ w.on_done, _router_error("The game started and then exited. Check game_get_output and editor_get_errors {\"source\": \"runtime\"} for the reason.") });
			}
			if (!w.finished && p_now_msec >= w.deadline_msec) {
				w.finished = true;
				done.push_back({ w.on_done, _router_error(w.saw_session ? vformat("The game is running but its AI bridge did not answer within %.0f s. It may be stuck loading or paused at a breakpoint.", w.timeout_msec / 1000.0) : vformat("The game did not connect to the editor within %.0f s. Check game_get_output and editor_get_errors for startup errors.", w.timeout_msec / 1000.0)) });
			}
		}
		if (w.finished && !w.ping_in_flight) {
			ready_waiters.erase(E);
		}
		E = N;
	}
	for (const Done &d : done) {
		d.cb.call(d.result);
	}
}

void AIGameRequestRouter::push_output(int p_session, const String &p_type, const String &p_text, uint64_t p_now_msec) {
	OutputLine line;
	line.id = next_output_id++;
	line.session = p_session;
	line.type = p_type;
	line.text = p_text;
	line.ticks_msec = p_now_msec;
	output.push_back(line);
	while (output.size() > output_capacity) {
		output.pop_front();
	}
}

Array AIGameRequestRouter::get_output(uint64_t p_since_id, int p_limit) const {
	Array ret;
	for (const List<OutputLine>::Element *E = output.back(); E && ret.size() < p_limit; E = E->prev()) {
		const OutputLine &l = E->get();
		if (l.id <= p_since_id) {
			break;
		}
		Dictionary d;
		d["id"] = l.id;
		d["type"] = l.type;
		d["text"] = l.text;
		d["session"] = l.session;
		d["ticks_msec"] = l.ticks_msec;
		ret.push_back(d);
	}
	ret.reverse();
	return ret;
}

String AIGameRequestRouter::format_runtime_error(const Dictionary &p_error) {
	String text = p_error.get("message", String());
	// push_error()/push_warning() report the engine's C++ location; the script frame is what the agent can fix.
	const Array stack = p_error.get("stack", Array());
	if (!stack.is_empty() && stack[0].get_type() == Variant::DICTIONARY) {
		const Dictionary frame = stack[0];
		return text + vformat(" (%s:%d in %s)", frame.get("file", ""), int(frame.get("line", 0)), frame.get("function", ""));
	}
	const String file = p_error.get("file", String());
	if (!file.is_empty()) {
		text += vformat(" (%s:%d)", file, int(p_error.get("line", 0)));
	}
	return text;
}

void AIGameRequestRouter::set_output_capacity(int p_capacity) {
	output_capacity = MAX(1, p_capacity);
	while (output.size() > output_capacity) {
		output.pop_front();
	}
}

AIGameRequestRouter::AIGameRequestRouter() {
	singleton = this;
}

AIGameRequestRouter::~AIGameRequestRouter() {
	// Nobody may wait forever: answer what is still pending.
	LocalVector<Callable> callbacks;
	for (const KeyValue<uint64_t, Request> &E : pending) {
		callbacks.push_back(E.value.on_reply);
	}
	pending.clear();
	for (ReadyWaiter &w : ready_waiters) {
		if (!w.finished) {
			callbacks.push_back(w.on_done);
		}
	}
	ready_waiters.clear();
	for (const Callable &cb : callbacks) {
		cb.call(_router_error("The editor closed the game bridge."));
	}
	if (singleton == this) {
		singleton = nullptr;
	}
}

// AIGameDebuggerPlugin

int AIGameDebuggerPlugin::Transport::get_active_session() const {
	const int count = plugin->get_sessions().size();
	for (int i = 0; i < count; i++) {
		Ref<EditorDebuggerSession> session = plugin->get_session(i);
		if (session.is_valid() && session->is_active()) {
			return i;
		}
	}
	return -1;
}

void AIGameDebuggerPlugin::Transport::send(int p_session, const String &p_message, const Array &p_data) {
	Ref<EditorDebuggerSession> session = plugin->get_session(p_session);
	ERR_FAIL_COND(session.is_null());
	session->send_message(p_message, p_data);
}

void AIGameDebuggerPlugin::_session_started(int p_session) {
	router->on_session_started(p_session, OS::get_singleton()->get_ticks_msec());
}

void AIGameDebuggerPlugin::_session_stopped(int p_session) {
	router->on_session_stopped(p_session, OS::get_singleton()->get_ticks_msec());
}

void AIGameDebuggerPlugin::_on_output(const String &p_message, int p_level, int p_session) {
	String type = "log";
	switch (p_level) {
		case EditorLog::MSG_TYPE_ERROR:
			type = "error";
			break;
		case EditorLog::MSG_TYPE_STD_RICH:
			type = "log_rich";
			break;
		case EditorLog::MSG_TYPE_WARNING:
			type = "warning";
			break;
		case EditorLog::MSG_TYPE_EDITOR:
			type = "editor";
			break;
		default:
			break;
	}
	router->push_output(p_session, type, p_message, OS::get_singleton()->get_ticks_msec());
}

void AIGameDebuggerPlugin::_on_runtime_error(const Dictionary &p_error, int p_session) {
	router->push_output(p_session, bool(p_error.get("is_warning", false)) ? "warning" : "error", AIGameRequestRouter::format_runtime_error(p_error), OS::get_singleton()->get_ticks_msec());
}

void AIGameDebuggerPlugin::setup_session(int p_session) {
	Ref<EditorDebuggerSession> session = get_session(p_session);
	ERR_FAIL_COND(session.is_null());
	session->connect(SNAME("started"), callable_mp(this, &AIGameDebuggerPlugin::_session_started).bind(p_session));
	session->connect(SNAME("stopped"), callable_mp(this, &AIGameDebuggerPlugin::_session_stopped).bind(p_session));
	// Sessions are created in the same order as the debugger tabs, so the index is also the tab index.
	ScriptEditorDebugger *debugger = EditorDebuggerNode::get_singleton() ? EditorDebuggerNode::get_singleton()->get_debugger(p_session) : nullptr;
	if (debugger) {
		debugger->connect(SceneStringName(output), callable_mp(this, &AIGameDebuggerPlugin::_on_output).bind(p_session));
		debugger->connect(SNAME("runtime_error"), callable_mp(this, &AIGameDebuggerPlugin::_on_runtime_error).bind(p_session));
	}
}

bool AIGameDebuggerPlugin::has_capture(const String &p_capture) const {
	return p_capture == "ai";
}

bool AIGameDebuggerPlugin::capture(const String &p_message, const Array &p_data, int p_session) {
	if (p_message == "ai:reply" && p_data.size() >= 2 && p_data[1].get_type() == Variant::DICTIONARY) {
		router->on_reply(p_session, p_data[0], p_data[1]);
	}
	return true;
}

void AIGameDebuggerPlugin::poll() {
	router->poll(OS::get_singleton()->get_ticks_msec());
}

AIGameDebuggerPlugin::AIGameDebuggerPlugin() {
	router = memnew(AIGameRequestRouter);
	transport.plugin = this;
	router->set_transport(&transport);
}

AIGameDebuggerPlugin::~AIGameDebuggerPlugin() {
	router->set_transport(nullptr);
	memdelete(router);
}

static Ref<AIGameDebuggerPlugin> game_debugger;

void ai_game_debugger_start(EditorPlugin *p_plugin) {
	ERR_FAIL_NULL(p_plugin);
	if (game_debugger.is_valid() || !EditorDebuggerNode::get_singleton()) {
		return;
	}
	game_debugger.instantiate();
	p_plugin->add_debugger_plugin(game_debugger);
}

void ai_game_debugger_poll() {
	if (game_debugger.is_valid()) {
		game_debugger->poll();
	}
}

void ai_game_debugger_stop(EditorPlugin *p_plugin) {
	if (game_debugger.is_null()) {
		return;
	}
	if (p_plugin && EditorDebuggerNode::get_singleton()) {
		p_plugin->remove_debugger_plugin(game_debugger);
	}
	game_debugger.unref();
}
