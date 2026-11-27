/**************************************************************************/
/*  ai_agent_backend.h                                                    */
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

// Owned by W5. The slot the chat dock drives: something that takes a user message and produces a stream of
// assistant output and tool calls.
//
// Backends:
//  - BUILTIN: AIAgentSession. Our own agent loop, talking to a provider API (AIProvider) with the user's
//    API key, running tools through AIOpsExecutor.
//  - EXTERNAL_CLI: TODO(M2). An external coding agent (Claude Code, Gemini CLI, Codex...) started as a
//    child process and driving the editor through our MCP server (MCPServer, origin "mcp:<session>").
//    Its transcript would be read from the CLI's stream-json output and mapped onto the same signals;
//    its tool calls already arrive through AIOpsExecutor, so approvals keep working unchanged.
//    Not implemented in milestone 1; the dock only offers the builtin backend.
//
// Every backend emits these signals (main thread):
//   text_delta(text: String)
//   thinking_delta(text: String)
//   tool_requested(info: Dictionary { op_id, id, name, input })
//   tool_finished(info: Dictionary { op_id, id, name, result })   result: AIToolResult::to_dict()
//   turn_finished(usage: Dictionary)
//   status_changed(status: String)   see the STATUS_* names below
//   error(message: String)           already redacted, shown to the user as is
//   finished(reason: String)         see the STOP_* names below; the backend is idle again

#include "core/object/class_db.h"
#include "core/object/ref_counted.h"

#define AI_AGENT_STATUS_IDLE "idle"
#define AI_AGENT_STATUS_STREAMING "streaming"
#define AI_AGENT_STATUS_RUNNING_TOOLS "running_tools"
#define AI_AGENT_STATUS_RETRYING "retrying" // The current response is discarded and requested again.

#define AI_AGENT_STOP_END_TURN "end_turn"
#define AI_AGENT_STOP_MAX_TOKENS "max_tokens"
#define AI_AGENT_STOP_MAX_TURNS "max_turns"
#define AI_AGENT_STOP_USER "user_stop"
#define AI_AGENT_STOP_ERROR "error"

class AIAgentBackend : public RefCounted {
	GDCLASS(AIAgentBackend, RefCounted);

protected:
	static void _bind_methods() {
		ADD_SIGNAL(MethodInfo("text_delta", PropertyInfo(Variant::STRING, "text")));
		ADD_SIGNAL(MethodInfo("thinking_delta", PropertyInfo(Variant::STRING, "text")));
		ADD_SIGNAL(MethodInfo("tool_requested", PropertyInfo(Variant::DICTIONARY, "info")));
		ADD_SIGNAL(MethodInfo("tool_finished", PropertyInfo(Variant::DICTIONARY, "info")));
		ADD_SIGNAL(MethodInfo("turn_finished", PropertyInfo(Variant::DICTIONARY, "usage")));
		ADD_SIGNAL(MethodInfo("status_changed", PropertyInfo(Variant::STRING, "status")));
		ADD_SIGNAL(MethodInfo("error", PropertyInfo(Variant::STRING, "message")));
		ADD_SIGNAL(MethodInfo("finished", PropertyInfo(Variant::STRING, "reason")));
	}

public:
	enum Kind {
		KIND_BUILTIN,
		KIND_EXTERNAL_CLI, // TODO(M2).
	};

	virtual Kind get_kind() const { return KIND_BUILTIN; }
	// Starts working on a new user message. Fails with ERR_BUSY while running.
	virtual Error send_user_message(const String &p_text) { return ERR_UNAVAILABLE; }
	// Called every frame on the main thread while running.
	virtual void process() {}
	// Stops as soon as possible; finished("user_stop") is emitted.
	virtual void stop() {}
	virtual bool is_running() const { return false; }
};
