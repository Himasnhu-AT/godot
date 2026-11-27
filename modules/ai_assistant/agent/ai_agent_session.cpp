/**************************************************************************/
/*  ai_agent_session.cpp                                                  */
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

#include "ai_agent_session.h"

#include "../core/ai_credentials.h"
#include "../core/ai_ops_executor.h"
#include "../core/ai_settings.h"
#include "../core/ai_tool_registry.h"

#include "core/object/callable_mp.h"
#include "core/os/os.h"

#ifdef TOOLS_ENABLED
#include "editor/settings/editor_settings.h"
#endif

bool AIAgentSession::is_retryable_error(int p_http_status, const String &p_text) {
	if (p_http_status == 408 || p_http_status == 409 || p_http_status == 429 || (p_http_status >= 500 && p_http_status <= 599)) {
		return true;
	}
	const String lower = p_text.to_lower();
	return lower.contains("overloaded") || lower.contains("rate_limit") || lower.contains("rate limit");
}

String AIAgentSession::truncate_tool_text(const String &p_text, int p_max_chars) {
	if (p_text.length() <= p_max_chars) {
		return p_text;
	}
	return p_text.substr(0, p_max_chars) + vformat("\n\n[Output truncated: showing the first %d of %d characters.]", p_max_chars, p_text.length());
}

void AIAgentSession::set_provider(const Ref<AIProvider> &p_provider) {
	ERR_FAIL_COND_MSG(state != STATE_IDLE, "Cannot change the AI provider while the agent is running.");
	provider = p_provider;
}

void AIAgentSession::set_conversation(const Ref<AIConversation> &p_conversation) {
	ERR_FAIL_COND_MSG(state != STATE_IDLE, "Cannot change the conversation while the agent is running.");
	conversation = p_conversation;
}

void AIAgentSession::_set_status(const String &p_status) {
	if (status == p_status) {
		return;
	}
	status = p_status;
	emit_signal(SNAME("status_changed"), status);
}

void AIAgentSession::_reset_turn() {
	partial_text = String();
	got_message_stop = false;
	turn_usage.clear();
	pending_tools.clear();
}

Error AIAgentSession::send_user_message(const String &p_text) {
	ERR_FAIL_COND_V(state != STATE_IDLE, ERR_BUSY);
	const String text = p_text.strip_edges();
	ERR_FAIL_COND_V(text.is_empty(), ERR_INVALID_PARAMETER);
	if (provider.is_null()) {
		emit_signal(SNAME("error"), String("No AI provider is configured."));
		return ERR_UNCONFIGURED;
	}
	if (conversation.is_null()) {
		conversation.instantiate();
	}
	conversation->set_provider_id(provider->get_config().id);
	conversation->set_model(provider->get_config().model);
	conversation->add_message(AIMessage::make_user_text(text));
	last_stop_reason = String();
	retry_count = 0;
	turn_count = 1;
	_start_turn();
	return OK;
}

void AIAgentSession::_start_turn() {
	_reset_turn();
	AIProviderRequest request;
	request.system = system_prompt;
	request.messages = conversation->get_messages();
	if (AIToolRegistry::get_singleton()) {
		request.tools = AIToolRegistry::get_singleton()->to_specs(include_remote_tools);
	}
	state = STATE_STREAMING;
	const Error err = provider->start_stream(request);
	if (err != OK) {
		_handle_error(vformat("Could not start the request (%s).", error_names[err]), 0);
		return;
	}
	_set_status(AI_AGENT_STATUS_STREAMING);
}

void AIAgentSession::process() {
	switch (state) {
		case STATE_IDLE:
			return;

		case STATE_RETRY_WAIT: {
			if (OS::get_singleton()->get_ticks_usec() >= retry_at_usec) {
				_start_turn();
			}
		} break;

		case STATE_STREAMING: {
			LocalVector<AIStreamEvent> events;
			provider->poll(events);
			for (const AIStreamEvent &ev : events) {
				_handle_event(ev);
				if (state != STATE_STREAMING) {
					break; // The response is over (MESSAGE_STOP or ERROR); anything after it is ignored.
				}
			}
			if (state == STATE_STREAMING && events.is_empty() && !provider->is_streaming()) {
				_handle_error("The response ended before it was complete.", 0);
			}
		} break;

		case STATE_WAITING_TOOLS: {
			for (const PendingTool &pt : pending_tools) {
				if (!pt.done) {
					return;
				}
			}
			_finish_tools();
		} break;
	}
}

void AIAgentSession::_handle_event(const AIStreamEvent &p_event) {
	switch (p_event.type) {
		case AIStreamEvent::TEXT_DELTA: {
			partial_text += p_event.text;
			emit_signal(SNAME("text_delta"), p_event.text);
		} break;
		case AIStreamEvent::THINKING_DELTA: {
			emit_signal(SNAME("thinking_delta"), p_event.text);
		} break;
		case AIStreamEvent::USAGE: {
			// Providers report running totals for the response: keep the latest value of each counter.
			for (const KeyValue<Variant, Variant> &kv : p_event.usage) {
				turn_usage[kv.key] = kv.value;
			}
		} break;
		case AIStreamEvent::MESSAGE_STOP: {
			_handle_message_stop(p_event);
		} break;
		case AIStreamEvent::ERROR: {
			_handle_error(p_event.text, p_event.http_status);
		} break;
		default:
			break;
	}
}

void AIAgentSession::_handle_message_stop(const AIStreamEvent &p_event) {
	got_message_stop = true;
	AIMessage message;
	if (!p_event.message.is_empty()) {
		message = AIMessage::from_dict(p_event.message);
	} else if (!partial_text.is_empty()) {
		message.content.push_back(AIContentBlock::make_text(partial_text));
	}
	message.role = AIMessage::ROLE_ASSISTANT;
	for (const KeyValue<Variant, Variant> &kv : p_event.usage) {
		turn_usage[kv.key] = kv.value;
	}
	if (!message.content.is_empty()) {
		conversation->add_message(message);
	}
	conversation->add_usage(turn_usage);
	for (const KeyValue<Variant, Variant> &kv : turn_usage) {
		const Variant::Type t = kv.value.get_type();
		if (t == Variant::INT || t == Variant::FLOAT) {
			usage_totals[kv.key] = int64_t(usage_totals.get(kv.key, 0)) + int64_t(kv.value);
		}
	}
	retry_count = 0;
	emit_signal(SNAME("turn_finished"), turn_usage.duplicate());

	for (const AIContentBlock &block : message.content) {
		if (block.type != AIContentBlock::TOOL_USE) {
			continue;
		}
		PendingTool pt;
		pt.id = block.id;
		pt.name = block.name;
		pt.input = block.input;
		pending_tools.push_back(pt);
	}
	if (pending_tools.is_empty()) {
		_finish(p_event.stop_reason == "max_tokens" ? AI_AGENT_STOP_MAX_TOKENS : AI_AGENT_STOP_END_TURN);
		return;
	}

	state = STATE_WAITING_TOOLS;
	_set_status(AI_AGENT_STATUS_RUNNING_TOOLS);
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	// Submit every call first: the executor only runs them in its next poll(), on this thread.
	for (PendingTool &pt : pending_tools) {
		if (executor) {
			pt.op_id = executor->submit(pt.name, pt.input, origin, callable_mp(this, &AIAgentSession::_on_tool_done));
		} else {
			pt.done = true;
			pt.result = AIToolResult::error("Tools are not available.").to_dict();
		}
	}
	for (uint32_t i = 0; i < pending_tools.size(); i++) {
		// Copy: a signal handler may stop the session, which clears pending_tools.
		const PendingTool pt = pending_tools[i];
		Dictionary info;
		info["op_id"] = pt.op_id;
		info["id"] = pt.id;
		info["name"] = pt.name;
		info["input"] = pt.input;
		emit_signal(SNAME("tool_requested"), info);
		if (state != STATE_WAITING_TOOLS) {
			return;
		}
	}
}

void AIAgentSession::_on_tool_done(uint64_t p_op_id, const Dictionary &p_result) {
	if (state != STATE_WAITING_TOOLS) {
		return; // Stopped meanwhile: the result was already replaced by "Cancelled".
	}
	for (PendingTool &pt : pending_tools) {
		if (pt.op_id != p_op_id || pt.done) {
			continue;
		}
		pt.done = true;
		pt.result = p_result;
		Dictionary info;
		info["op_id"] = pt.op_id;
		info["id"] = pt.id;
		info["name"] = pt.name;
		info["result"] = p_result;
		emit_signal(SNAME("tool_finished"), info);
		return;
	}
}

void AIAgentSession::_append_tool_results(const String &p_unfinished_reason) {
	AIMessage results;
	results.role = AIMessage::ROLE_USER;
	for (const PendingTool &pt : pending_tools) {
		AIContentBlock block;
		block.type = AIContentBlock::TOOL_RESULT;
		block.id = pt.id;
		block.name = pt.name;
		if (pt.done) {
			const AIToolResult r = AIToolResult::from_dict(pt.result);
			block.text = truncate_tool_text(r.text);
			block.is_error = r.is_error;
			block.images = r.images;
		} else {
			block.text = p_unfinished_reason;
			block.is_error = true;
		}
		results.content.push_back(block);
	}
	pending_tools.clear();
	if (!results.content.is_empty()) {
		conversation->add_message(results);
	}
}

void AIAgentSession::_finish_tools() {
	_append_tool_results(String());
	if (turn_count >= max_turns) {
		emit_signal(SNAME("error"), vformat("Stopped after %d turns (the limit set in %s).", turn_count, AI_SETTING_MAX_TURNS));
		_finish(AI_AGENT_STOP_MAX_TURNS);
		return;
	}
	turn_count++;
	_start_turn();
}

void AIAgentSession::_handle_error(const String &p_text, int p_http_status) {
	const String text = AICredentials::redact(p_text.is_empty() ? String("Unknown error.") : p_text);
	if (is_retryable_error(p_http_status, text) && retry_count < MAX_RETRIES) {
		const uint64_t delay = retry_base_delay_usec << retry_count;
		retry_count++;
		if (provider.is_valid() && provider->is_streaming()) {
			provider->cancel();
		}
		retry_at_usec = OS::get_singleton()->get_ticks_usec() + delay;
		state = STATE_RETRY_WAIT;
		_set_status(AI_AGENT_STATUS_RETRYING);
		return;
	}
	if (provider.is_valid() && provider->is_streaming()) {
		provider->cancel();
	}
	emit_signal(SNAME("error"), p_http_status > 0 ? vformat("%s (HTTP %d)", text, p_http_status) : text);
	_finish(AI_AGENT_STOP_ERROR);
}

void AIAgentSession::stop() {
	switch (state) {
		case STATE_IDLE:
			return;
		case STATE_STREAMING: {
			if (provider.is_valid()) {
				provider->cancel();
			}
			if (!partial_text.is_empty()) {
				AIMessage partial;
				partial.role = AIMessage::ROLE_ASSISTANT;
				partial.content.push_back(AIContentBlock::make_text(partial_text));
				conversation->add_message(partial);
			}
		} break;
		case STATE_WAITING_TOOLS: {
			const String reason = "Cancelled by the user.";
			AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
			LocalVector<Dictionary> cancelled;
			for (const PendingTool &pt : pending_tools) {
				if (pt.done) {
					continue;
				}
				if (executor && pt.op_id != 0) {
					executor->cancel(pt.op_id);
				}
				Dictionary info;
				info["op_id"] = pt.op_id;
				info["id"] = pt.id;
				info["name"] = pt.name;
				info["result"] = AIToolResult::error(reason).to_dict();
				cancelled.push_back(info);
			}
			_append_tool_results(reason);
			state = STATE_IDLE; // Late results from the executor are ignored from now on.
			for (const Dictionary &info : cancelled) {
				emit_signal(SNAME("tool_finished"), info);
			}
		} break;
		case STATE_RETRY_WAIT:
			break;
	}
	_finish(AI_AGENT_STOP_USER);
}

void AIAgentSession::_finish(const String &p_reason) {
	state = STATE_IDLE;
	pending_tools.clear();
	partial_text = String();
	last_stop_reason = p_reason;
	_set_status(AI_AGENT_STATUS_IDLE);
	emit_signal(SNAME("finished"), p_reason);
}

AIAgentSession::AIAgentSession() {
	status = AI_AGENT_STATUS_IDLE;
#ifdef TOOLS_ENABLED
	if (EditorSettings::get_singleton() && EditorSettings::get_singleton()->has_setting(AI_SETTING_MAX_TURNS)) {
		set_max_turns(ai_get_setting(AI_SETTING_MAX_TURNS, 25));
	}
#endif
}

AIAgentSession::~AIAgentSession() {
	if (state == STATE_STREAMING && provider.is_valid()) {
		provider->cancel();
	}
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	if (executor && state == STATE_WAITING_TOOLS) {
		for (const PendingTool &pt : pending_tools) {
			if (!pt.done && pt.op_id != 0) {
				executor->cancel(pt.op_id);
			}
		}
	}
}
