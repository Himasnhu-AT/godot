/**************************************************************************/
/*  ai_provider_util.cpp                                                  */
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

#include "ai_provider_util.h"

#include "core/io/json.h"

static const int MAX_ERROR_BODY = 65536;
// Whole request including streaming. Long thinking turns can take many minutes (Google recommends >= 20).
static const int DEFAULT_TIMEOUT_MS = 1200000;

String AIStreamingProvider::to_json(const Variant &p_value) {
	return JSON::stringify(p_value, "", false);
}

Dictionary AIStreamingProvider::parse_json_object(const String &p_json, bool *r_ok) {
	if (r_ok) {
		*r_ok = false;
	}
	if (p_json.strip_edges().is_empty()) {
		return Dictionary();
	}
	JSON json;
	if (json.parse(p_json) != OK) {
		return Dictionary();
	}
	const Variant v = json.get_data();
	if (v.get_type() != Variant::DICTIONARY) {
		return Dictionary();
	}
	if (r_ok) {
		*r_ok = true;
	}
	return v;
}

Dictionary AIStreamingProvider::object_schema(const Dictionary &p_schema) {
	Dictionary schema = p_schema.duplicate(true);
	if (!schema.has("type")) {
		schema["type"] = "object";
	}
	if (String(schema["type"]) == "object" && !schema.has("properties")) {
		schema["properties"] = Dictionary();
	}
	return schema;
}

String AIStreamingProvider::_redact(const String &p_text) const {
	if (config.api_key.length() >= 4) {
		return p_text.replace(config.api_key, "***");
	}
	return p_text;
}

String AIStreamingProvider::_base_url() const {
	String base = config.base_url.strip_edges();
	while (base.ends_with("/")) {
		base = base.substr(0, base.length() - 1);
	}
	return base;
}

int AIStreamingProvider::_get_timeout_ms() const {
	const int timeout = config.extra.get("timeout_ms", DEFAULT_TIMEOUT_MS);
	return timeout > 0 ? timeout : DEFAULT_TIMEOUT_MS;
}

void AIStreamingProvider::_add_common_headers(Vector<String> &r_headers) const {
	r_headers.push_back("Content-Type: application/json");
	r_headers.push_back("Accept: text/event-stream");
	const Dictionary extra_headers = config.extra.get("headers", Dictionary());
	for (const KeyValue<Variant, Variant> &kv : extra_headers) {
		const String name = String(kv.key).strip_edges();
		const String value = String(kv.value).strip_edges();
		// Header injection guard: one header per entry.
		if (name.is_empty() || name.contains_char(':') || name.contains_char('\n') || name.contains_char('\r') || value.contains_char('\n') || value.contains_char('\r')) {
			continue;
		}
		r_headers.push_back(name + ": " + value);
	}
}

Error AIStreamingProvider::_build_http_request(const AIProviderRequest &p_request, AIHttpRequest &r_request, String &r_error) {
	r_error = "This provider does not implement requests.";
	return ERR_UNAVAILABLE;
}

String AIStreamingProvider::_get_error_message(const Variant &p_error_json) const {
	Variant v = p_error_json;
	if (v.get_type() == Variant::ARRAY && Array(v).size() > 0) {
		v = Array(v)[0]; // Gemini streams errors as a JSON array.
	}
	if (v.get_type() != Variant::DICTIONARY) {
		return String();
	}
	const Dictionary d = v;
	const Variant err = d.get("error", Variant());
	if (err.get_type() == Variant::DICTIONARY) {
		const Dictionary e = err;
		String msg = e.get("message", String());
		String kind = e.get("type", e.get("status", String()));
		if (kind.is_empty() && e.get("code", Variant()).get_type() == Variant::STRING) {
			kind = e["code"];
		}
		if (!kind.is_empty() && !msg.is_empty()) {
			return kind + ": " + msg;
		}
		return msg.is_empty() ? kind : msg;
	}
	if (err.get_type() == Variant::STRING) {
		return err;
	}
	return d.get("message", String());
}

void AIStreamingProvider::_emit(const AIStreamEvent &p_event) {
	ERR_FAIL_NULL(out);
	out->push_back(p_event);
}

int AIStreamingProvider::_add_block(const AIContentBlock &p_block) {
	blocks.push_back(p_block);
	return blocks.size() - 1;
}

void AIStreamingProvider::_append_text(int p_index, const String &p_text) {
	ERR_FAIL_INDEX(p_index, blocks.size());
	if (p_text.is_empty()) {
		return;
	}
	AIContentBlock &b = blocks.write[p_index];
	b.text += p_text;
	AIStreamEvent ev;
	ev.type = b.type == AIContentBlock::THINKING ? AIStreamEvent::THINKING_DELTA : AIStreamEvent::TEXT_DELTA;
	ev.index = p_index;
	ev.text = p_text;
	_emit(ev);
}

int AIStreamingProvider::_append_to_open_block(AIContentBlock::Type p_type, const String &p_text, int &r_open_index) {
	if (r_open_index < 0 || r_open_index != blocks.size() - 1 || blocks[r_open_index].type != p_type) {
		AIContentBlock b;
		b.type = p_type;
		r_open_index = _add_block(b);
	}
	_append_text(r_open_index, p_text);
	return r_open_index;
}

void AIStreamingProvider::_emit_tool_use_start(int p_index) {
	ERR_FAIL_INDEX(p_index, blocks.size());
	AIStreamEvent ev;
	ev.type = AIStreamEvent::TOOL_USE_START;
	ev.index = p_index;
	ev.tool_id = blocks[p_index].id;
	ev.tool_name = blocks[p_index].name;
	_emit(ev);
}

void AIStreamingProvider::_emit_tool_use_delta(int p_index, const String &p_partial_json) {
	if (p_partial_json.is_empty()) {
		return;
	}
	AIStreamEvent ev;
	ev.type = AIStreamEvent::TOOL_USE_DELTA;
	ev.index = p_index;
	ev.text = p_partial_json;
	_emit(ev);
}

void AIStreamingProvider::_finish_tool_use(int p_index, const String &p_json) {
	bool ok = false;
	Dictionary input = parse_json_object(p_json, &ok);
	if (!ok && !p_json.strip_edges().is_empty()) {
		// Keep the raw text so the agent can report the malformed call back to the model.
		input["_raw_arguments"] = p_json;
	}
	_finish_tool_use(p_index, input);
}

void AIStreamingProvider::_finish_tool_use(int p_index, const Dictionary &p_input) {
	ERR_FAIL_INDEX(p_index, blocks.size());
	AIContentBlock &b = blocks.write[p_index];
	b.input = p_input;
	AIStreamEvent ev;
	ev.type = AIStreamEvent::TOOL_USE_STOP;
	ev.index = p_index;
	ev.tool_id = b.id;
	ev.tool_name = b.name;
	ev.tool_input = p_input;
	_emit(ev);
}

void AIStreamingProvider::_merge_usage(const Dictionary &p_usage) {
	if (p_usage.is_empty()) {
		return;
	}
	for (const KeyValue<Variant, Variant> &kv : p_usage) {
		usage[kv.key] = kv.value;
	}
	AIStreamEvent ev;
	ev.type = AIStreamEvent::USAGE;
	ev.usage = usage.duplicate();
	_emit(ev);
}

bool AIStreamingProvider::_has_tool_use() const {
	for (const AIContentBlock &b : blocks) {
		if (b.type == AIContentBlock::TOOL_USE) {
			return true;
		}
	}
	return false;
}

void AIStreamingProvider::_finish_message(const String &p_stop_reason) {
	if (finished) {
		return;
	}
	finished = true;
	AIMessage msg;
	msg.role = AIMessage::ROLE_ASSISTANT;
	for (const AIContentBlock &b : blocks) {
		// Drop empty text blocks (providers reject them when the history is sent back).
		if (b.type == AIContentBlock::TEXT && b.text.is_empty() && b.opaque.is_empty()) {
			continue;
		}
		msg.content.push_back(b);
	}
	AIStreamEvent ev;
	ev.type = AIStreamEvent::MESSAGE_STOP;
	ev.stop_reason = p_stop_reason;
	ev.usage = usage.duplicate();
	ev.message = msg.to_dict();
	_emit(ev);
}

void AIStreamingProvider::_finish_error(const String &p_text, int p_http_status) {
	if (finished) {
		return;
	}
	finished = true;
	AIStreamEvent ev;
	ev.type = AIStreamEvent::ERROR;
	ev.text = _redact(p_text);
	ev.http_status = p_http_status;
	_emit(ev);
}

Error AIStreamingProvider::start_stream(const AIProviderRequest &p_request) {
	ERR_FAIL_COND_V_MSG(streaming, ERR_BUSY, "A stream is already running on this provider.");
	if (http.is_valid()) {
		http->cancel();
		http.unref();
	}
	sse.reset();
	http_status = 0;
	http_error = false;
	error_body.clear();
	finished = false;
	blocks.clear();
	usage = Dictionary();
	_reset_stream_state();

	AIHttpRequest req;
	req.timeout_ms = _get_timeout_ms();
	String error;
	const Error err = _build_http_request(p_request, req, error);
	if (err != OK) {
		ERR_PRINT("AI provider: " + _redact(error));
		return err;
	}
	http.instantiate();
	http->set_threaded(threaded_transport);
	streaming = true;
	// A start failure is reported as a FAILED event, which poll() turns into an ERROR.
	http->start(req);
	return OK;
}

void AIStreamingProvider::_drain_sse() {
	while (!finished && sse.has_event()) {
		_on_sse_event(sse.pop_event());
	}
}

void AIStreamingProvider::_finish_with_http_error() {
	String body;
	body.append_utf8((const char *)error_body.ptr(), error_body.size());
	String msg;
	JSON json;
	if (json.parse(body) == OK) {
		msg = _get_error_message(json.get_data());
	}
	if (msg.is_empty()) {
		msg = body.strip_edges().left(500);
	}
	_finish_error(vformat("HTTP %d%s", http_status, msg.is_empty() ? String() : ": " + msg), http_status);
}

void AIStreamingProvider::_handle_http_event(const AIHttpEvent &p_event) {
	switch (p_event.type) {
		case AIHttpEvent::RESPONSE: {
			http_status = p_event.status;
			http_error = http_status < 200 || http_status >= 300;
			if (!http_error) {
				AIStreamEvent ev;
				ev.type = AIStreamEvent::MESSAGE_START;
				_emit(ev);
			}
		} break;
		case AIHttpEvent::DATA: {
			if (http_error) {
				if (error_body.size() < MAX_ERROR_BODY) {
					error_body.append_array(p_event.data);
				}
			} else {
				sse.feed(p_event.data);
				_drain_sse();
			}
		} break;
		case AIHttpEvent::DONE: {
			if (http_error) {
				_finish_with_http_error();
				break;
			}
			sse.finish();
			_drain_sse();
			if (!finished) {
				_on_body_end();
			}
			if (!finished) {
				_finish_error("The response stream ended before the model finished.", http_status);
			}
		} break;
		case AIHttpEvent::FAILED: {
			if (http_error) {
				_finish_with_http_error();
				break;
			}
			if (http_status != 0) {
				// Whatever complete events arrived before the connection broke are still delivered.
				sse.finish();
				_drain_sse();
			}
			_finish_error(http_status != 0 ? "The response stream was interrupted: " + p_event.error : p_event.error, http_status);
		} break;
	}
}

void AIStreamingProvider::poll(LocalVector<AIStreamEvent> &r_events) {
	if (!streaming || http.is_null()) {
		return;
	}
	out = &r_events;
	if (!threaded_transport) {
		http->poll();
	}
	LocalVector<AIHttpEvent> events;
	http->drain(events);
	for (const AIHttpEvent &ev : events) {
		if (finished) {
			break;
		}
		_handle_http_event(ev);
	}
	if (finished) {
		streaming = false;
		http->cancel();
	}
	out = nullptr;
}

void AIStreamingProvider::cancel() {
	if (!streaming) {
		return;
	}
	streaming = false;
	finished = true;
	if (http.is_valid()) {
		http->cancel();
	}
}

AIStreamingProvider::~AIStreamingProvider() {
	if (http.is_valid()) {
		http->cancel();
	}
}
