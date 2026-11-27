/**************************************************************************/
/*  provider_anthropic.cpp                                                */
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

#include "provider_anthropic.h"

static const char *PROVIDER_TAG = "anthropic";

static Dictionary _image_source(const String &p_media_type, const String &p_data) {
	Dictionary source;
	source["type"] = "base64";
	source["media_type"] = p_media_type.is_empty() ? String("image/png") : p_media_type;
	source["data"] = p_data;
	Dictionary img;
	img["type"] = "image";
	img["source"] = source;
	return img;
}

static Array _convert_content(const AIMessage &p_message) {
	Array content;
	for (const AIContentBlock &b : p_message.content) {
		Dictionary c;
		switch (b.type) {
			case AIContentBlock::TEXT: {
				if (b.text.is_empty()) {
					continue; // Empty text blocks are rejected.
				}
				c["type"] = "text";
				c["text"] = b.text;
			} break;
			case AIContentBlock::IMAGE: {
				c = _image_source(b.media_type, b.data);
			} break;
			case AIContentBlock::TOOL_USE: {
				c["type"] = "tool_use";
				c["id"] = b.id;
				c["name"] = b.name;
				c["input"] = b.input;
			} break;
			case AIContentBlock::TOOL_RESULT: {
				c["type"] = "tool_result";
				c["tool_use_id"] = b.id;
				Array parts;
				if (!b.text.is_empty() || b.images.is_empty()) {
					Dictionary t;
					t["type"] = "text";
					t["text"] = b.text.is_empty() ? String("(no output)") : b.text;
					parts.push_back(t);
				}
				for (int i = 0; i < b.images.size(); i++) {
					const Dictionary img = b.images[i];
					parts.push_back(_image_source(img.get("media_type", "image/png"), img.get("data", String())));
				}
				c["content"] = parts;
				if (b.is_error) {
					c["is_error"] = true;
				}
			} break;
			case AIContentBlock::THINKING: {
				// Thinking blocks only round-trip to the provider that signed them.
				if (String(b.opaque.get("provider", String())) != PROVIDER_TAG) {
					continue;
				}
				if (b.opaque.has("redacted_data")) {
					c["type"] = "redacted_thinking";
					c["data"] = b.opaque["redacted_data"];
				} else if (b.opaque.has("signature")) {
					c["type"] = "thinking";
					c["thinking"] = b.text;
					c["signature"] = b.opaque["signature"];
				} else {
					continue;
				}
			} break;
		}
		content.push_back(c);
	}
	return content;
}

Dictionary AIProviderAnthropic::build_body(const AIProviderConfig &p_config, const AIProviderRequest &p_request) {
	const bool prompt_cache = p_config.extra.get("prompt_cache", true);
	Dictionary cache_control;
	cache_control["type"] = "ephemeral";

	Dictionary body;
	body["model"] = p_config.model;
	body["max_tokens"] = p_config.max_tokens;
	body["stream"] = true;

	if (!p_request.system.is_empty()) {
		Dictionary sys;
		sys["type"] = "text";
		sys["text"] = p_request.system;
		if (prompt_cache) {
			sys["cache_control"] = cache_control;
		}
		Array system;
		system.push_back(sys);
		body["system"] = system;
	}

	Array messages;
	for (const AIMessage &m : p_request.messages) {
		const Array content = _convert_content(m);
		if (content.is_empty()) {
			continue;
		}
		Dictionary msg;
		msg["role"] = m.role == AIMessage::ROLE_ASSISTANT ? "assistant" : "user";
		msg["content"] = content;
		messages.push_back(msg);
	}
	// Cache breakpoint on the last cacheable block of the conversation, so every agent turn reuses the prefix.
	if (prompt_cache && !messages.is_empty()) {
		Dictionary last = messages[messages.size() - 1];
		Array content = last["content"];
		Dictionary block = content[content.size() - 1];
		const String type = block["type"];
		if (type != "thinking" && type != "redacted_thinking") {
			block["cache_control"] = cache_control;
		}
	}
	body["messages"] = messages;

	if (!p_request.tools.is_empty()) {
		Array tools;
		for (int i = 0; i < p_request.tools.size(); i++) {
			const AIToolSpec &spec = p_request.tools[i];
			Dictionary t;
			t["name"] = spec.name;
			t["description"] = spec.description;
			t["input_schema"] = object_schema(spec.input_schema);
			if (prompt_cache && i == p_request.tools.size() - 1) {
				t["cache_control"] = cache_control;
			}
			tools.push_back(t);
		}
		body["tools"] = tools;
	}

	bool thinking = false;
	if (p_config.extra.get("thinking", Variant()).get_type() == Variant::DICTIONARY) {
		// Passed through as given, e.g. {"type": "adaptive"} or {"type": "enabled", "budget_tokens": 4096}.
		body["thinking"] = p_config.extra["thinking"];
		thinking = String(Dictionary(p_config.extra["thinking"]).get("type", "")) != "disabled";
	} else if (int(p_config.extra.get("thinking_budget", 0)) > 0) {
		Dictionary t;
		t["type"] = "enabled";
		t["budget_tokens"] = int(p_config.extra["thinking_budget"]);
		body["thinking"] = t;
		thinking = true;
	}
	if (p_config.extra.has("effort")) {
		Dictionary output_config;
		output_config["effort"] = p_config.extra["effort"];
		body["output_config"] = output_config;
	}
	// Temperature is not allowed together with extended thinking.
	if (p_config.temperature >= 0.0 && !thinking) {
		body["temperature"] = p_config.temperature;
	}
	return body;
}

Error AIProviderAnthropic::_build_http_request(const AIProviderRequest &p_request, AIHttpRequest &r_request, String &r_error) {
	if (config.model.is_empty()) {
		r_error = "No model configured.";
		return ERR_UNCONFIGURED;
	}
	r_request.url = _base_url() + "/v1/messages";
	r_request.method = HTTPClient::METHOD_POST;
	_add_common_headers(r_request.headers);
	r_request.headers.push_back("anthropic-version: " + String(config.extra.get("anthropic_version", "2023-06-01")));
	if (!config.api_key.is_empty()) {
		r_request.headers.push_back("x-api-key: " + config.api_key);
	}
	r_request.body = to_json(build_body(config, p_request));
	return OK;
}

void AIProviderAnthropic::_reset_stream_state() {
	block_map.clear();
	partial_json.clear();
	stop_reason = String();
}

Dictionary AIProviderAnthropic::convert_usage(const Dictionary &p_usage) {
	Dictionary u;
	static const char *keys[] = { "input_tokens", "output_tokens", "cache_creation_input_tokens", "cache_read_input_tokens" };
	for (const char *key : keys) {
		const Variant v = p_usage.get(key, Variant());
		if (v.get_type() == Variant::INT || v.get_type() == Variant::FLOAT) {
			u[key] = int64_t(v);
		}
	}
	return u;
}

void AIProviderAnthropic::_on_sse_event(const SSEEvent &p_event) {
	bool ok = false;
	const Dictionary data = parse_json_object(p_event.data, &ok);
	if (!ok) {
		return;
	}
	const String type = data.get("type", p_event.event);

	if (type == "message_start") {
		const Dictionary message = data.get("message", Dictionary());
		_merge_usage(convert_usage(message.get("usage", Dictionary())));
	} else if (type == "content_block_start") {
		const int index = data.get("index", 0);
		const Dictionary cb = data.get("content_block", Dictionary());
		const String cb_type = cb.get("type", "");
		AIContentBlock b;
		if (cb_type == "text") {
			b.type = AIContentBlock::TEXT;
			const int bi = _add_block(b);
			block_map[index] = bi;
			_append_text(bi, cb.get("text", String()));
		} else if (cb_type == "tool_use") {
			b.type = AIContentBlock::TOOL_USE;
			b.id = cb.get("id", String());
			b.name = cb.get("name", String());
			const int bi = _add_block(b);
			block_map[index] = bi;
			partial_json[bi] = String();
			_emit_tool_use_start(bi);
		} else if (cb_type == "thinking") {
			b.type = AIContentBlock::THINKING;
			b.opaque["provider"] = PROVIDER_TAG;
			if (cb.has("signature") && !String(cb["signature"]).is_empty()) {
				b.opaque["signature"] = cb["signature"];
			}
			const int bi = _add_block(b);
			block_map[index] = bi;
			_append_text(bi, cb.get("thinking", String()));
		} else if (cb_type == "redacted_thinking") {
			b.type = AIContentBlock::THINKING;
			b.opaque["provider"] = PROVIDER_TAG;
			b.opaque["redacted_data"] = cb.get("data", String());
			block_map[index] = _add_block(b);
		}
		// Server tool blocks (web search...) are not requested by this client and are ignored.
	} else if (type == "content_block_delta") {
		const int index = data.get("index", 0);
		if (!block_map.has(index)) {
			return;
		}
		const int bi = block_map[index];
		const Dictionary delta = data.get("delta", Dictionary());
		const String delta_type = delta.get("type", "");
		if (delta_type == "text_delta") {
			_append_text(bi, delta.get("text", String()));
		} else if (delta_type == "thinking_delta") {
			_append_text(bi, delta.get("thinking", String()));
		} else if (delta_type == "signature_delta") {
			blocks.write[bi].opaque["signature"] = String(blocks[bi].opaque.get("signature", String())) + String(delta.get("signature", String()));
		} else if (delta_type == "input_json_delta") {
			const String part = delta.get("partial_json", String());
			partial_json[bi] += part;
			_emit_tool_use_delta(bi, part);
		}
	} else if (type == "content_block_stop") {
		const int index = data.get("index", 0);
		if (!block_map.has(index)) {
			return;
		}
		const int bi = block_map[index];
		if (blocks[bi].type == AIContentBlock::TOOL_USE) {
			_finish_tool_use(bi, partial_json[bi]);
		}
	} else if (type == "message_delta") {
		const Dictionary delta = data.get("delta", Dictionary());
		if (delta.get("stop_reason", Variant()).get_type() == Variant::STRING) {
			stop_reason = delta["stop_reason"];
		}
		_merge_usage(convert_usage(data.get("usage", Dictionary())));
	} else if (type == "message_stop") {
		_finish_message(stop_reason.is_empty() ? (_has_tool_use() ? String("tool_use") : String("end_turn")) : stop_reason);
	} else if (type == "error") {
		const String msg = _get_error_message(data);
		// Mid-stream errors arrive after a 200 response; map the error type to the status it would have had.
		const String kind = Dictionary(data.get("error", Dictionary())).get("type", "");
		int status = 0;
		if (kind == "overloaded_error") {
			status = 529;
		} else if (kind == "rate_limit_error") {
			status = 429;
		} else if (kind == "api_error") {
			status = 500;
		}
		_finish_error(msg.is_empty() ? String("The provider reported an error.") : msg, status);
	}
	// "ping" and unknown events are ignored.
}
