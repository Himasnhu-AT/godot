/**************************************************************************/
/*  ai_types.h                                                            */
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

// FROZEN CONTRACT (milestone 1). Changes need the lead's review: every workstream builds on these types.

#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

// How dangerous a tool call is. Drives the approval policy.
enum class AIRisk {
	READ, // No side effects.
	EDIT_UNDOABLE, // Changes the edited scene through EditorUndoRedoManager.
	WRITE_FS, // Writes files in the project (not undoable through the editor).
	EXECUTE, // Runs code or external processes (play the game, remote MCP tools).
	DESTRUCTIVE, // Deletes data.
	RUNTIME, // Affects only the running game session (input, live properties), nothing persistent.
};

enum class AIApprovalMode {
	ASK_ALWAYS, // Every non-READ call asks.
	AUTO_UNDOABLE, // READ and EDIT_UNDOABLE run, the rest asks. Default.
	AUTO_EXCEPT_DESTRUCTIVE, // Everything but DESTRUCTIVE runs.
};

enum class AIApprovalDecision {
	ALLOW,
	ASK,
	DENY,
};

const char *ai_risk_to_string(AIRisk p_risk);

// One block of message content, provider-neutral.
struct AIContentBlock {
	enum Type {
		TEXT,
		IMAGE, // media_type + data (base64).
		TOOL_USE, // id, name, input.
		TOOL_RESULT, // id (tool_use id), name (tool name), text, images, is_error.
		THINKING, // text; provider-specific signature data kept in opaque.
	};

	Type type = TEXT;
	String text;
	String id;
	String name;
	Dictionary input;
	bool is_error = false;
	String media_type;
	String data; // base64 for IMAGE.
	Array images; // TOOL_RESULT images: Array of { "media_type": String, "data": String(base64) }.
	Dictionary opaque; // Provider round-trip data (thinking signatures, Gemini thoughtSignature, ...).

	Dictionary to_dict() const;
	static AIContentBlock from_dict(const Dictionary &p_dict);

	static AIContentBlock make_text(const String &p_text);
	static AIContentBlock make_tool_use(const String &p_id, const String &p_name, const Dictionary &p_input);
};

struct AIMessage {
	enum Role {
		ROLE_USER,
		ROLE_ASSISTANT,
	};

	Role role = ROLE_USER;
	Vector<AIContentBlock> content;

	String get_text() const; // Concatenated TEXT blocks.
	Dictionary to_dict() const;
	static AIMessage from_dict(const Dictionary &p_dict);
	static AIMessage make_user_text(const String &p_text);
};

// A tool as advertised to a model or to MCP clients.
struct AIToolSpec {
	String name;
	String description;
	Dictionary input_schema; // JSON Schema object ({"type":"object","properties":{...},"required":[...]}).
};

struct AIToolResult {
	bool is_error = false;
	String text;
	Array images; // Array of { "media_type": String, "data": String(base64) }.
	Dictionary structured; // Optional machine-readable result (MCP structuredContent).

	static AIToolResult ok(const String &p_text, const Dictionary &p_structured = Dictionary());
	static AIToolResult error(const String &p_text);

	Dictionary to_dict() const;
	static AIToolResult from_dict(const Dictionary &p_dict);
	// MCP CallToolResult: { "content": [...], "isError": bool, "structuredContent"?: {...} }.
	Dictionary to_mcp() const;
	static AIToolResult from_mcp(const Dictionary &p_result);
};

// Normalized streaming event emitted by every provider.
struct AIStreamEvent {
	enum Type {
		MESSAGE_START,
		TEXT_DELTA, // text
		THINKING_DELTA, // text
		TOOL_USE_START, // index, tool_id, tool_name
		TOOL_USE_DELTA, // index, text (partial JSON, informational)
		TOOL_USE_STOP, // index, tool_id, tool_name, tool_input (complete, parsed)
		USAGE, // usage { input_tokens, output_tokens, ... }
		MESSAGE_STOP, // stop_reason ("end_turn" | "tool_use" | "max_tokens" | ...), message: the complete assistant AIMessage::to_dict()
		ERROR, // text, http_status
	};

	Type type = TEXT_DELTA;
	int index = -1;
	String text;
	String tool_id;
	String tool_name;
	Dictionary tool_input;
	String stop_reason;
	Dictionary usage;
	Dictionary message; // MESSAGE_STOP only: AIMessage::to_dict() of the whole assistant turn (text, tool_use, thinking).
	Dictionary opaque;
	int http_status = 0;
};
