/**************************************************************************/
/*  ai_debug_bridge.h                                                     */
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

// Owned by W2. Collects editor errors (through an error handler, from any thread) and errors of the running
// game (through ScriptEditorDebugger's runtime_error signal) in a ring buffer, read by editor_get_errors.

#include "core/error/error_macros.h"
#include "core/object/object.h"
#include "core/os/mutex.h"
#include "core/templates/hash_set.h"
#include "core/templates/list.h"

class Node;
class ScriptEditorDebugger;

class AIDebugBridge : public Object {
	GDCLASS(AIDebugBridge, Object);

	static AIDebugBridge *singleton;

	struct Entry {
		uint64_t id = 0;
		Dictionary data; // source, type, message, file, line, function, stack, time...
	};

	mutable Mutex mutex;
	List<Entry> entries;
	uint64_t next_id = 1;
	int capacity = 500;
	ErrorHandlerList error_handler;
	HashSet<ObjectID> connected_debuggers;

	static void _error_handler(void *p_self, const char *p_function, const char *p_file, int p_line, const char *p_error, const char *p_message, bool p_editor_notify, ErrorHandlerType p_type);
	void _on_node_added(Node *p_node);
	void _connect_debuggers_in(Node *p_node);
	void _connect_debugger(ScriptEditorDebugger *p_debugger);
	void _on_runtime_error(const Dictionary &p_error);

public:
	static AIDebugBridge *get_singleton() { return singleton; }

	// Thread-safe. p_source is "editor" or "runtime". Returns the entry id.
	uint64_t push_entry(const String &p_source, const Dictionary &p_data);
	// Thread-safe. Entries with id > p_since_id from p_source ("editor", "runtime" or "all"), oldest first,
	// at most p_limit (the newest ones).
	Array get_entries(uint64_t p_since_id, const String &p_source, int p_limit) const;
	uint64_t get_last_id() const;
	void set_capacity(int p_capacity);
	void clear();

	AIDebugBridge();
	~AIDebugBridge();
};
