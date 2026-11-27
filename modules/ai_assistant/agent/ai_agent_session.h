/**************************************************************************/
/*  ai_agent_session.h                                                    */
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

// Owned by W5. The builtin agent loop: streams a provider response, runs the requested tools through
// AIOpsExecutor, sends the results back, and repeats until the model ends its turn.

#include "../providers/ai_provider.h"
#include "ai_agent_backend.h"
#include "ai_conversation.h"

class AIAgentSession : public AIAgentBackend {
	GDCLASS(AIAgentSession, AIAgentBackend);

public:
	enum State {
		STATE_IDLE,
		STATE_STREAMING,
		STATE_WAITING_TOOLS,
		STATE_RETRY_WAIT,
	};

	static constexpr int MAX_RETRIES = 3;
	static constexpr int TOOL_RESULT_MAX_CHARS = 50000;

private:
	struct PendingTool {
		uint64_t op_id = 0;
		String id;
		String name;
		Dictionary input;
		bool done = false;
		Dictionary result; // AIToolResult::to_dict().
	};

	Ref<AIProvider> provider;
	Ref<AIConversation> conversation;
	String system_prompt;
	int max_turns = 25;
	bool include_remote_tools = true;
	String origin = "chat";

	State state = STATE_IDLE;
	int turn_count = 0; // Provider requests for the current user message (retries excluded).
	int retry_count = 0;
	uint64_t retry_base_delay_usec = 1000000;
	uint64_t retry_at_usec = 0;

	// Current response.
	String partial_text;
	bool got_message_stop = false;
	Dictionary turn_usage;
	LocalVector<PendingTool> pending_tools;

	Dictionary usage_totals;
	String last_stop_reason;
	String status;

	void _set_status(const String &p_status);
	void _start_turn();
	void _handle_event(const AIStreamEvent &p_event);
	void _handle_message_stop(const AIStreamEvent &p_event);
	void _handle_error(const String &p_text, int p_http_status);
	void _on_tool_done(uint64_t p_op_id, const Dictionary &p_result);
	void _finish_tools();
	void _append_tool_results(const String &p_unfinished_reason);
	void _finish(const String &p_reason);
	void _reset_turn();

public:
	static bool is_retryable_error(int p_http_status, const String &p_text);
	// Shortens text over TOOL_RESULT_MAX_CHARS and appends a note saying so.
	static String truncate_tool_text(const String &p_text, int p_max_chars = TOOL_RESULT_MAX_CHARS);

	virtual Kind get_kind() const override { return KIND_BUILTIN; }

	void set_provider(const Ref<AIProvider> &p_provider);
	Ref<AIProvider> get_provider() const { return provider; }
	void set_conversation(const Ref<AIConversation> &p_conversation);
	Ref<AIConversation> get_conversation() const { return conversation; }
	void set_system_prompt(const String &p_prompt) { system_prompt = p_prompt; }
	String get_system_prompt() const { return system_prompt; }
	void set_max_turns(int p_max_turns) { max_turns = MAX(1, p_max_turns); }
	int get_max_turns() const { return max_turns; }
	void set_include_remote_tools(bool p_include) { include_remote_tools = p_include; }
	// Tests use a zero delay.
	void set_retry_base_delay_usec(uint64_t p_usec) { retry_base_delay_usec = p_usec; }

	virtual Error send_user_message(const String &p_text) override;
	virtual void process() override;
	virtual void stop() override;
	virtual bool is_running() const override { return state != STATE_IDLE; }

	State get_state() const { return state; }
	String get_status() const { return status; }
	int get_turn_count() const { return turn_count; }
	String get_last_stop_reason() const { return last_stop_reason; }
	Dictionary get_usage_totals() const { return usage_totals; }

	AIAgentSession();
	~AIAgentSession();
};
