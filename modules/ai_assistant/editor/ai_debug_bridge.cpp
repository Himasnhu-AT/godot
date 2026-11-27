/**************************************************************************/
/*  ai_debug_bridge.cpp                                                   */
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

#include "ai_debug_bridge.h"

#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "editor/debugger/editor_debugger_node.h"
#include "editor/debugger/script_editor_debugger.h"
#include "scene/main/scene_tree.h"

AIDebugBridge *AIDebugBridge::singleton = nullptr;

// Errors raised while recording an error must not recurse into the handler.
static thread_local bool in_error_handler = false;

void AIDebugBridge::_error_handler(void *p_self, const char *p_function, const char *p_file, int p_line, const char *p_error, const char *p_message, bool p_editor_notify, ErrorHandlerType p_type) {
	if (in_error_handler) {
		return;
	}
	in_error_handler = true;
	AIDebugBridge *self = static_cast<AIDebugBridge *>(p_self);
	Dictionary d;
	switch (p_type) {
		case ERR_HANDLER_WARNING:
			d["type"] = "warning";
			break;
		case ERR_HANDLER_SCRIPT:
			d["type"] = "script_error";
			break;
		case ERR_HANDLER_SHADER:
			d["type"] = "shader_error";
			break;
		default:
			d["type"] = "error";
			break;
	}
	const String error = String::utf8(p_error);
	const String message = String::utf8(p_message);
	d["message"] = message.is_empty() ? error : message;
	if (!message.is_empty()) {
		d["condition"] = error;
	}
	d["file"] = String::utf8(p_file);
	d["line"] = p_line;
	d["function"] = String::utf8(p_function);
	d["is_warning"] = p_type == ERR_HANDLER_WARNING;
	self->push_entry("editor", d);
	in_error_handler = false;
}

uint64_t AIDebugBridge::push_entry(const String &p_source, const Dictionary &p_data) {
	MutexLock lock(mutex);
	Entry e;
	e.id = next_id++;
	e.data = p_data.duplicate();
	e.data["id"] = e.id;
	e.data["source"] = p_source;
	if (!e.data.has("type")) {
		e.data["type"] = bool(e.data.get("is_warning", false)) ? "warning" : "error";
	}
	if (!e.data.has("ticks_msec")) {
		e.data["ticks_msec"] = OS::get_singleton()->get_ticks_msec();
	}
	entries.push_back(e);
	while (entries.size() > capacity) {
		entries.pop_front();
	}
	return e.id;
}

Array AIDebugBridge::get_entries(uint64_t p_since_id, const String &p_source, int p_limit) const {
	MutexLock lock(mutex);
	Array ret;
	const bool all = p_source.is_empty() || p_source == "all";
	// Walk from the newest entry so only the last p_limit are kept, then restore chronological order.
	for (const List<Entry>::Element *E = entries.back(); E && ret.size() < p_limit; E = E->prev()) {
		if (E->get().id <= p_since_id) {
			break;
		}
		if (!all && String(E->get().data["source"]) != p_source) {
			continue;
		}
		ret.push_back(E->get().data.duplicate());
	}
	ret.reverse();
	return ret;
}

uint64_t AIDebugBridge::get_last_id() const {
	MutexLock lock(mutex);
	return next_id - 1;
}

void AIDebugBridge::set_capacity(int p_capacity) {
	MutexLock lock(mutex);
	capacity = MAX(1, p_capacity);
	while (entries.size() > capacity) {
		entries.pop_front();
	}
}

void AIDebugBridge::clear() {
	MutexLock lock(mutex);
	entries.clear();
}

void AIDebugBridge::_on_runtime_error(const Dictionary &p_error) {
	Dictionary d = p_error.duplicate();
	d["type"] = bool(p_error.get("is_warning", false)) ? "warning" : "error";
	push_entry("runtime", d);
}

void AIDebugBridge::_connect_debugger(ScriptEditorDebugger *p_debugger) {
	if (connected_debuggers.has(p_debugger->get_instance_id())) {
		return;
	}
	connected_debuggers.insert(p_debugger->get_instance_id());
	p_debugger->connect(SNAME("runtime_error"), callable_mp(this, &AIDebugBridge::_on_runtime_error));
}

void AIDebugBridge::_connect_debuggers_in(Node *p_node) {
	if (ScriptEditorDebugger *debugger = Object::cast_to<ScriptEditorDebugger>(p_node)) {
		_connect_debugger(debugger);
		return;
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_connect_debuggers_in(p_node->get_child(i));
	}
}

void AIDebugBridge::_on_node_added(Node *p_node) {
	// The debugger dock adds a ScriptEditorDebugger per extra game instance.
	if (ScriptEditorDebugger *debugger = Object::cast_to<ScriptEditorDebugger>(p_node)) {
		_connect_debugger(debugger);
	}
}

AIDebugBridge::AIDebugBridge() {
	singleton = this;
	error_handler.errfunc = &AIDebugBridge::_error_handler;
	error_handler.userdata = this;
	add_error_handler(&error_handler);

	if (EditorDebuggerNode::get_singleton()) {
		_connect_debuggers_in(EditorDebuggerNode::get_singleton());
	}
	if (SceneTree::get_singleton()) {
		SceneTree::get_singleton()->connect(SNAME("node_added"), callable_mp(this, &AIDebugBridge::_on_node_added));
	}
}

AIDebugBridge::~AIDebugBridge() {
	remove_error_handler(&error_handler);
	if (SceneTree::get_singleton()) {
		const Callable cb = callable_mp(this, &AIDebugBridge::_on_node_added);
		if (SceneTree::get_singleton()->is_connected(SNAME("node_added"), cb)) {
			SceneTree::get_singleton()->disconnect(SNAME("node_added"), cb);
		}
	}
	if (singleton == this) {
		singleton = nullptr;
	}
}
