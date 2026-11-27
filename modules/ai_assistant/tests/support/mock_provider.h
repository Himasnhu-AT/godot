/**************************************************************************/
/*  mock_provider.h                                                       */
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

// Test helper (W5). An AIProvider that replays scripted AIStreamEvent lists, one list per request, and records
// every request it receives. Never touches the network.

#include "../../providers/ai_provider.h"

class AIMockProvider : public AIProvider {
	GDCLASS(AIMockProvider, AIProvider);

public:
	Vector<Vector<AIStreamEvent>> turns; // One scripted response per start_stream().
	Vector<AIProviderRequest> requests; // Every request received, in order.
	int events_per_poll = 1; // Deliver the response in pieces, like a real stream.
	bool hold = false; // While true, poll() delivers nothing (the response is "in flight").
	int cancel_count = 0;

private:
	int next_turn = 0;
	Vector<AIStreamEvent> current;
	int current_pos = 0;
	bool streaming = false;

public:
	virtual Error start_stream(const AIProviderRequest &p_request) override {
		requests.push_back(p_request);
		if (next_turn >= turns.size()) {
			return ERR_UNAVAILABLE;
		}
		current = turns[next_turn++];
		current_pos = 0;
		streaming = true;
		return OK;
	}

	virtual void poll(LocalVector<AIStreamEvent> &r_events) override {
		if (!streaming || hold) {
			return;
		}
		for (int i = 0; i < events_per_poll && current_pos < current.size(); i++) {
			r_events.push_back(current[current_pos++]);
		}
		if (current_pos >= current.size()) {
			streaming = false;
		}
	}

	virtual void cancel() override {
		cancel_count++;
		streaming = false;
	}

	virtual bool is_streaming() const override { return streaming; }

	// Event builders.
	static AIStreamEvent text_delta(const String &p_text) {
		AIStreamEvent ev;
		ev.type = AIStreamEvent::TEXT_DELTA;
		ev.text = p_text;
		return ev;
	}

	static AIStreamEvent usage(int p_input, int p_output) {
		AIStreamEvent ev;
		ev.type = AIStreamEvent::USAGE;
		ev.usage["input_tokens"] = p_input;
		ev.usage["output_tokens"] = p_output;
		return ev;
	}

	static AIStreamEvent message_stop(const AIMessage &p_message, const String &p_stop_reason) {
		AIStreamEvent ev;
		ev.type = AIStreamEvent::MESSAGE_STOP;
		ev.stop_reason = p_stop_reason;
		AIMessage m = p_message;
		m.role = AIMessage::ROLE_ASSISTANT;
		ev.message = m.to_dict();
		return ev;
	}

	static AIStreamEvent error(int p_http_status, const String &p_text) {
		AIStreamEvent ev;
		ev.type = AIStreamEvent::ERROR;
		ev.http_status = p_http_status;
		ev.text = p_text;
		return ev;
	}

	// A complete text-only response.
	static Vector<AIStreamEvent> text_turn(const String &p_text, const String &p_stop_reason = "end_turn") {
		Vector<AIStreamEvent> events;
		AIStreamEvent start;
		start.type = AIStreamEvent::MESSAGE_START;
		events.push_back(start);
		events.push_back(text_delta(p_text.substr(0, p_text.length() / 2)));
		events.push_back(text_delta(p_text.substr(p_text.length() / 2)));
		events.push_back(usage(10, 5));
		AIMessage m;
		m.content.push_back(AIContentBlock::make_text(p_text));
		events.push_back(message_stop(m, p_stop_reason));
		return events;
	}

	// A response that asks for one tool call.
	static Vector<AIStreamEvent> tool_turn(const String &p_tool_id, const String &p_tool_name, const Dictionary &p_input) {
		Vector<AIStreamEvent> events;
		AIStreamEvent ev;
		ev.type = AIStreamEvent::TOOL_USE_START;
		ev.index = 0;
		ev.tool_id = p_tool_id;
		ev.tool_name = p_tool_name;
		events.push_back(ev);
		ev.type = AIStreamEvent::TOOL_USE_STOP;
		ev.tool_input = p_input;
		events.push_back(ev);
		events.push_back(usage(20, 8));
		AIMessage m;
		m.content.push_back(AIContentBlock::make_tool_use(p_tool_id, p_tool_name, p_input));
		events.push_back(message_stop(m, "tool_use"));
		return events;
	}
};
