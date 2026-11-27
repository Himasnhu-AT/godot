/**************************************************************************/
/*  provider_openai_chat.cpp                                              */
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

#include "provider_openai_chat.h"

static const char *PROVIDER_TAG = "openai_chat";

static String _data_url(const String &p_media_type, const String &p_data) {
	return "data:" + (p_media_type.is_empty() ? String("image/png") : p_media_type) + ";base64," + p_data;
}

static Dictionary _image_part(const String &p_media_type, const String &p_data) {
	Dictionary url;
	url["url"] = _data_url(p_media_type, p_data);
	Dictionary part;
	part["type"] = "image_url";
	part["image_url"] = url;
	return part;
}

static void _convert_message(const AIMessage &p_message, bool p_send_reasoning, Array &r_messages) {
	if (p_message.role == AIMessage::ROLE_ASSISTANT) {
		String text;
		String reasoning;
		Array tool_calls;
		for (const AIContentBlock &b : p_message.content) {
			if (b.type == AIContentBlock::TEXT) {
				text += b.text;
			} else if (b.type == AIContentBlock::THINKING && String(b.opaque.get("provider", String())) == PROVIDER_TAG) {
				reasoning += b.text;
			} else if (b.type == AIContentBlock::TOOL_USE) {
				Dictionary fn;
				fn["name"] = b.name;
				fn["arguments"] = AIStreamingProvider::to_json(b.input);
				Dictionary tc;
				tc["id"] = b.id;
				tc["type"] = "function";
				tc["function"] = fn;
				tool_calls.push_back(tc);
			}
		}
		Dictionary msg;
		msg["role"] = "assistant";
		if (tool_calls.is_empty()) {
			msg["content"] = text;
		} else {
			msg["content"] = text.is_empty() ? Variant() : Variant(text);
			msg["tool_calls"] = tool_calls;
		}
		if (p_send_reasoning && !reasoning.is_empty()) {
			msg["reasoning_content"] = reasoning;
		}
		r_messages.push_back(msg);
		return;
	}

	// User turn: tool results first (they must follow the assistant tool_calls directly), then the rest.
	Array parts;
	Array tool_images;
	bool has_image = false;
	for (const AIContentBlock &b : p_message.content) {
		if (b.type == AIContentBlock::TOOL_RESULT) {
			Dictionary msg;
			msg["role"] = "tool";
			msg["tool_call_id"] = b.id;
			String text = b.text;
			if (b.is_error) {
				text = "Error: " + text;
			}
			if (!b.images.is_empty()) {
				text += vformat("\n(%d image(s) attached in the next user message.)", b.images.size());
				for (int i = 0; i < b.images.size(); i++) {
					const Dictionary img = b.images[i];
					tool_images.push_back(_image_part(img.get("media_type", "image/png"), img.get("data", String())));
				}
			}
			msg["content"] = text;
			r_messages.push_back(msg);
		} else if (b.type == AIContentBlock::TEXT) {
			if (b.text.is_empty()) {
				continue;
			}
			Dictionary part;
			part["type"] = "text";
			part["text"] = b.text;
			parts.push_back(part);
		} else if (b.type == AIContentBlock::IMAGE) {
			parts.push_back(_image_part(b.media_type, b.data));
			has_image = true;
		}
	}
	if (!tool_images.is_empty()) {
		Dictionary label;
		label["type"] = "text";
		label["text"] = "Images returned by the tool calls above:";
		parts.push_front(label);
		for (int i = 0; i < tool_images.size(); i++) {
			parts.push_back(tool_images[i]);
		}
		has_image = true;
	}
	if (parts.is_empty()) {
		return;
	}
	Dictionary msg;
	msg["role"] = "user";
	if (!has_image) {
		// Plain string content is accepted by every compatible server.
		String text;
		for (int i = 0; i < parts.size(); i++) {
			text += String(i > 0 ? "\n\n" : "") + String(Dictionary(parts[i])["text"]);
		}
		msg["content"] = text;
	} else {
		msg["content"] = parts;
	}
	r_messages.push_back(msg);
}

Dictionary AIProviderOpenAIChat::build_body(const AIProviderConfig &p_config, const AIProviderRequest &p_request) {
	Dictionary body;
	body["model"] = p_config.model;
	body["stream"] = true;
	if (bool(p_config.extra.get("stream_usage", true))) {
		Dictionary stream_options;
		stream_options["include_usage"] = true;
		body["stream_options"] = stream_options;
	}
	if (p_config.max_tokens > 0) {
		body[String(p_config.extra.get("max_tokens_field", "max_tokens"))] = p_config.max_tokens;
	}
	if (p_config.temperature >= 0.0) {
		body["temperature"] = p_config.temperature;
	}
	if (p_config.extra.has("reasoning_effort")) {
		body["reasoning_effort"] = p_config.extra["reasoning_effort"];
	}

	Array messages;
	if (!p_request.system.is_empty()) {
		Dictionary sys;
		sys["role"] = "system";
		sys["content"] = p_request.system;
		messages.push_back(sys);
	}
	const bool send_reasoning = p_config.extra.get("send_reasoning_content", true);
	for (const AIMessage &m : p_request.messages) {
		_convert_message(m, send_reasoning, messages);
	}
	body["messages"] = messages;

	if (!p_request.tools.is_empty()) {
		Array tools;
		for (const AIToolSpec &spec : p_request.tools) {
			Dictionary fn;
			fn["name"] = spec.name;
			fn["description"] = spec.description;
			fn["parameters"] = object_schema(spec.input_schema);
			Dictionary t;
			t["type"] = "function";
			t["function"] = fn;
			tools.push_back(t);
		}
		body["tools"] = tools;
	}

	const Dictionary extra_body = p_config.extra.get("body", Dictionary());
	for (const KeyValue<Variant, Variant> &kv : extra_body) {
		body[kv.key] = kv.value;
	}
	return body;
}

String AIProviderOpenAIChat::map_finish_reason(const String &p_reason, bool p_has_tool_use) {
	if (p_reason == "tool_calls" || p_reason == "function_call") {
		return "tool_use";
	}
	if (p_has_tool_use) {
		return "tool_use"; // Some servers (Ollama) report "stop" for tool calls.
	}
	if (p_reason == "length") {
		return "max_tokens";
	}
	if (p_reason == "content_filter") {
		return "refusal";
	}
	return "end_turn";
}

Error AIProviderOpenAIChat::_build_http_request(const AIProviderRequest &p_request, AIHttpRequest &r_request, String &r_error) {
	if (config.model.is_empty()) {
		r_error = "No model configured.";
		return ERR_UNCONFIGURED;
	}
	r_request.url = _base_url() + "/chat/completions";
	r_request.method = HTTPClient::METHOD_POST;
	_add_common_headers(r_request.headers);
	if (!config.api_key.is_empty()) {
		r_request.headers.push_back("Authorization: Bearer " + config.api_key);
	}
	r_request.body = to_json(build_body(config, p_request));
	return OK;
}

void AIProviderOpenAIChat::_reset_stream_state() {
	tool_blocks.clear();
	tool_args.clear();
	open_tools.clear();
	open_text = -1;
	open_thinking = -1;
	finish_reason = String();
}

void AIProviderOpenAIChat::_close_tool_calls() {
	for (int bi : open_tools) {
		_finish_tool_use(bi, tool_args[bi]);
	}
	open_tools.clear();
}

void AIProviderOpenAIChat::_finalize() {
	_close_tool_calls();
	_finish_message(map_finish_reason(finish_reason, _has_tool_use()));
}

void AIProviderOpenAIChat::_on_body_end() {
	// Tolerate servers that end the body without "[DONE]" once a finish_reason arrived.
	if (!finish_reason.is_empty()) {
		_finalize();
	}
}

static Dictionary _convert_usage(const Dictionary &p_usage) {
	Dictionary u;
	u["input_tokens"] = int64_t(p_usage.get("prompt_tokens", 0));
	u["output_tokens"] = int64_t(p_usage.get("completion_tokens", 0));
	const Dictionary prompt_details = p_usage.get("prompt_tokens_details", Dictionary());
	if (prompt_details.has("cached_tokens")) {
		u["cache_read_input_tokens"] = int64_t(prompt_details["cached_tokens"]);
	} else if (p_usage.has("prompt_cache_hit_tokens")) {
		u["cache_read_input_tokens"] = int64_t(p_usage["prompt_cache_hit_tokens"]); // DeepSeek.
	} else if (p_usage.get("cached_tokens", Variant()).get_type() == Variant::INT) {
		u["cache_read_input_tokens"] = int64_t(p_usage["cached_tokens"]); // Kimi.
	}
	const Dictionary completion_details = p_usage.get("completion_tokens_details", Dictionary());
	if (completion_details.has("reasoning_tokens")) {
		u["reasoning_tokens"] = int64_t(completion_details["reasoning_tokens"]);
	}
	return u;
}

void AIProviderOpenAIChat::_on_sse_event(const SSEEvent &p_event) {
	const String raw = p_event.data.strip_edges();
	if (raw == "[DONE]") {
		_finalize();
		return;
	}
	bool ok = false;
	const Dictionary data = parse_json_object(raw, &ok);
	if (!ok) {
		return;
	}
	if (data.has("error")) {
		const String msg = _get_error_message(data);
		const Variant code = Dictionary(data.get("error", Dictionary())).get("code", Variant());
		_finish_error(msg.is_empty() ? String("The provider reported an error.") : msg, code.get_type() == Variant::INT ? int(code) : 0);
		return;
	}
	if (data.get("usage", Variant()).get_type() == Variant::DICTIONARY) {
		_merge_usage(_convert_usage(data["usage"]));
	}
	const Array choices = data.get("choices", Array());
	if (choices.is_empty()) {
		return;
	}
	const Dictionary choice = choices[0];
	const Dictionary delta = choice.get("delta", Dictionary());

	// Reasoning text: "reasoning_content" (Kimi, DeepSeek, vLLM) or "reasoning" (OpenRouter, Ollama).
	String reasoning;
	if (delta.get("reasoning_content", Variant()).get_type() == Variant::STRING) {
		reasoning = delta["reasoning_content"];
	} else if (delta.get("reasoning", Variant()).get_type() == Variant::STRING) {
		reasoning = delta["reasoning"];
	}
	if (!reasoning.is_empty()) {
		if (open_thinking < 0 || open_thinking != blocks.size() - 1) {
			AIContentBlock b;
			b.type = AIContentBlock::THINKING;
			b.opaque["provider"] = PROVIDER_TAG;
			open_thinking = _add_block(b);
		}
		_append_text(open_thinking, reasoning);
	}

	if (delta.get("content", Variant()).get_type() == Variant::STRING) {
		const String text = delta["content"];
		if (!text.is_empty()) {
			_append_to_open_block(AIContentBlock::TEXT, text, open_text);
		}
	}

	const Array tool_calls = delta.get("tool_calls", Array());
	for (int i = 0; i < tool_calls.size(); i++) {
		const Dictionary tc = tool_calls[i];
		const int tc_index = tc.get("index", i);
		const Dictionary fn = tc.get("function", Dictionary());
		int bi;
		if (!tool_blocks.has(tc_index)) {
			AIContentBlock b;
			b.type = AIContentBlock::TOOL_USE;
			b.id = tc.get("id", String());
			if (b.id.is_empty()) {
				b.id = "call_" + itos(blocks.size()); // Some local servers omit ids.
			}
			b.name = fn.get("name", String());
			bi = _add_block(b);
			tool_blocks[tc_index] = bi;
			tool_args[bi] = String();
			open_tools.push_back(bi);
			_emit_tool_use_start(bi);
		} else {
			bi = tool_blocks[tc_index];
			if (blocks[bi].name.is_empty() && fn.get("name", Variant()).get_type() == Variant::STRING) {
				blocks.write[bi].name = fn["name"];
			}
		}
		const Variant args = fn.get("arguments", Variant());
		String part;
		if (args.get_type() == Variant::STRING) {
			part = args;
		} else if (args.get_type() == Variant::DICTIONARY) {
			part = to_json(args); // Some servers send the arguments as an object.
		}
		if (!part.is_empty()) {
			tool_args[bi] += part;
			_emit_tool_use_delta(bi, part);
		}
	}

	if (choice.get("finish_reason", Variant()).get_type() == Variant::STRING) {
		finish_reason = choice["finish_reason"];
		_close_tool_calls();
		// MESSAGE_STOP waits for "[DONE]" so the usage chunk that follows is included.
	}
}
