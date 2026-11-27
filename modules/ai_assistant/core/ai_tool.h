/**************************************************************************/
/*  ai_tool.h                                                             */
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

// FROZEN CONTRACT (milestone 1).

#include "ai_types.h"

#include "core/object/ref_counted.h"
#include "core/variant/callable.h"

struct AIToolContext {
	uint64_t op_id = 0;
	String origin; // "chat", "mcp:<session id>", "test".
};

// Base class for every tool the agent or an MCP client can call.
// Tools run on the main thread only (AIOpsExecutor guarantees this).
// Undoable tools create their own EditorUndoRedoManager action named "AI: <what>".
class AITool : public RefCounted {
	GDCLASS(AITool, RefCounted);

public:
	virtual String get_name() const { return String(); }
	virtual String get_description() const { return String(); }
	virtual Dictionary get_input_schema() const; // Default: an empty object schema.
	virtual AIRisk get_risk() const { return AIRisk::READ; }
	virtual bool is_undoable() const { return false; }
	// Remote tools (MCP client) and tools that need several frames (screenshots of the running game)
	// return true and implement execute_async().
	virtual bool is_async() const { return false; }

	// Synchronous execution. Called only when is_async() is false.
	virtual AIToolResult execute(const Dictionary &p_args, const AIToolContext &p_context);
	// Asynchronous execution. Must eventually call p_done exactly once with AIToolResult::to_dict().
	// Default implementation runs execute() and calls p_done immediately.
	virtual void execute_async(const Dictionary &p_args, const AIToolContext &p_context, const Callable &p_done);

	AIToolSpec get_spec() const;

	// Helpers for implementations.
	static Dictionary make_schema(const Dictionary &p_properties, const PackedStringArray &p_required = PackedStringArray());
	static Dictionary make_property(const String &p_type, const String &p_description);
};
