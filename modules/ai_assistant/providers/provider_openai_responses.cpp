/**************************************************************************/
/*  provider_openai_responses.cpp                                         */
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

#include "provider_openai_responses.h"

static const char *PROVIDER_TAG = "openai_responses";

static String _data_url(const String &p_media_type, const String &p_data) {
	return "data:" + (p_media_type.is_empty() ? String("image/png") : p_media_type) + ";base64," + p_data;
}

static Dictionary _input_image(const String &p_media_type, const String &p_data) {
	Dictionary part;
	part["type"] = "input_image";
	part["image_url"] = _data_url(p_media_type, p_data);
	return part;
}

static void _convert_message(const AIMessage &p_message, Array &r_input) {
	if (p_message.role == AIMessage::ROLE_ASSISTANT) {
		// Items keep the order of the blocks: reasoning must precede the function calls it produced.
		for (const AIContentBlock &b : p_message.content) {
			if (b.type == AIContentBlock::TEXT) {
				if (b.text.is_empty()) {
					continue;
				}
				Dictionary msg;
				msg["type"] = "message";
				msg["role"] = "assistant";
				msg["content"] = b.text;
				r_input.push_back(msg);
			} else if (b.type == AIContentBlock::TOOL_USE) {
				Dictionary fc;
				fc["type"] = "function_call";
				fc["call_id"] = b.id;
				fc["name"] = b.name;
				fc["arguments"] = AIStreamingProvider::to_json(b.input);
				r_input.push_back(fc);
			} else if (b.type == AIContentBlock::THINKING && String(b.opaque.get("provider", String())) == PROVIDER_TAG) {
				const Dictionary item = b.opaque.get("item", Dictionary());
				if (item.has("encrypted_content")) {
					Dictionary reasoning;
					reasoning["type"] = "reasoning";
					reasoning["id"] = item.get("id", String());
					reasoning["summary"] = item.get("summary", Array());
					reasoning["encrypted_content"] = item["encrypted_content"];
					r_input.push_back(reasoning);
				}
			}
		}
		return;
	}

	Array parts;
	for (const AIContentBlock &b : p_message.content) {
		if (b.type == AIContentBlock::TOOL_RESULT) {
			Dictionary out;
			out["type"] = "function_call_output";
			out["call_id"] = b.id;
			const String text = b.is_error ? "Error: " + b.text : b.text;
			if (b.images.is_empty()) {
				out["output"] = text;
			} else {
				Array output;
				Dictionary t;
				t["type"] = "input_text";
				t["text"] = text;
				output.push_back(t);
				for (int i = 0; i < b.images.size(); i++) {
					const Dictionary img = b.images[i];
					output.push_back(_input_image(img.get("media_type", "image/png"), img.get("data", String())));
				}
				out["output"] = output;
			}
			r_input.push_back(out);
		} else if (b.type == AIContentBlock::TEXT) {
			if (b.text.is_empty()) {
				continue;
			}
			Dictionary part;
			part["type"] = "input_text";
			part["text"] = b.text;
			parts.push_back(part);
		} else if (b.type == AIContentBlock::IMAGE) {
			parts.push_back(_input_image(b.media_type, b.data));
		}
	}
	if (!parts.is_empty()) {
		Dictionary msg;
		msg["type"] = "message";
		msg["role"] = "user";
		msg["content"] = parts;
		r_input.push_back(msg);
	}
}

Dictionary AIProviderOpenAIResponses::build_body(const AIProviderConfig &p_config, const AIProviderRequest &p_request) {
	Dictionary body;
	body["model"] = p_config.model;
	body["stream"] = true;
	body["store"] = false;
	if (p_config.max_tokens > 0) {
		body["max_output_tokens"] = p_config.max_tokens;
	}
	if (p_config.temperature >= 0.0) {
		body["temperature"] = p_config.temperature;
	}
	if (!p_request.system.is_empty()) {
		body["instructions"] = p_request.system;
	}
	if (p_config.extra.has("reasoning_effort")) {
		Dictionary reasoning;
		reasoning["effort"] = p_config.extra["reasoning_effort"];
		reasoning["summary"] = p_config.extra.get("reasoning_summary", "auto");
		body["reasoning"] = reasoning;
	}
	if (bool(p_config.extra.get("include_encrypted_reasoning", true))) {
		Array include;
		include.push_back("reasoning.encrypted_content");
		body["include"] = include;
	}

	Array input;
	for (const AIMessage &m : p_request.messages) {
		_convert_message(m, input);
	}
	body["input"] = input;

	if (!p_request.tools.is_empty()) {
		Array tools;
		for (const AIToolSpec &spec : p_request.tools) {
			Dictionary t;
			t["type"] = "function";
			t["name"] = spec.name;
			t["description"] = spec.description;
			t["parameters"] = object_schema(spec.input_schema);
			t["strict"] = false;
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

Error AIProviderOpenAIResponses::_build_http_request(const AIProviderRequest &p_request, AIHttpRequest &r_request, String &r_error) {
	if (config.model.is_empty()) {
		r_error = "No model configured.";
		return ERR_UNCONFIGURED;
	}
	r_request.url = _base_url() + "/responses";
	r_request.method = HTTPClient::METHOD_POST;
	_add_common_headers(r_request.headers);
	if (!config.api_key.is_empty()) {
		r_request.headers.push_back("Authorization: Bearer " + config.api_key);
	}
	r_request.body = to_json(build_body(config, p_request));
	return OK;
}

void AIProviderOpenAIResponses::_reset_stream_state() {
	item_blocks.clear();
	tool_args.clear();
	tool_done.clear();
}

int AIProviderOpenAIResponses::_block_for_output(int p_output_index, AIContentBlock::Type p_type) {
	if (item_blocks.has(p_output_index)) {
		return item_blocks[p_output_index];
	}
	AIContentBlock b;
	b.type = p_type;
	if (p_type == AIContentBlock::THINKING) {
		b.opaque["provider"] = PROVIDER_TAG;
	}
	const int bi = _add_block(b);
	item_blocks[p_output_index] = bi;
	return bi;
}

static Dictionary _convert_usage(const Dictionary &p_usage) {
	Dictionary u;
	u["input_tokens"] = int64_t(p_usage.get("input_tokens", 0));
	u["output_tokens"] = int64_t(p_usage.get("output_tokens", 0));
	const Dictionary in_details = p_usage.get("input_tokens_details", Dictionary());
	if (in_details.has("cached_tokens")) {
		u["cache_read_input_tokens"] = int64_t(in_details["cached_tokens"]);
	}
	const Dictionary out_details = p_usage.get("output_tokens_details", Dictionary());
	if (out_details.has("reasoning_tokens")) {
		u["reasoning_tokens"] = int64_t(out_details["reasoning_tokens"]);
	}
	return u;
}

void AIProviderOpenAIResponses::_finish_response(const Dictionary &p_response, bool p_incomplete) {
	// Close any function call whose "done" events were not seen.
	for (const KeyValue<int, int> &kv : item_blocks) {
		const int bi = kv.value;
		if (blocks[bi].type == AIContentBlock::TOOL_USE && !tool_done.has(bi)) {
			tool_done[bi] = true;
			_finish_tool_use(bi, tool_args[bi]);
		}
	}
	if (p_response.get("usage", Variant()).get_type() == Variant::DICTIONARY) {
		_merge_usage(_convert_usage(p_response["usage"]));
	}
	String stop_reason = _has_tool_use() ? "tool_use" : "end_turn";
	if (p_incomplete) {
		const Dictionary details = p_response.get("incomplete_details", Dictionary());
		const String reason = details.get("reason", "");
		stop_reason = reason == "content_filter" ? String("refusal") : String("max_tokens");
	}
	_finish_message(stop_reason);
}

void AIProviderOpenAIResponses::_on_sse_event(const SSEEvent &p_event) {
	bool ok = false;
	const Dictionary data = parse_json_object(p_event.data, &ok);
	if (!ok) {
		return;
	}
	const String type = data.get("type", p_event.event);
	const int output_index = data.get("output_index", -1);

	if (type == "response.output_item.added") {
		const Dictionary item = data.get("item", Dictionary());
		const String item_type = item.get("type", "");
		if (item_type == "function_call") {
			const int bi = _block_for_output(output_index, AIContentBlock::TOOL_USE);
			AIContentBlock &b = blocks.write[bi];
			b.id = item.get("call_id", String());
			b.name = item.get("name", String());
			b.opaque["provider"] = PROVIDER_TAG;
			b.opaque["item_id"] = item.get("id", String());
			tool_args[bi] = item.get("arguments", String());
			_emit_tool_use_start(bi);
		} else if (item_type == "reasoning") {
			_block_for_output(output_index, AIContentBlock::THINKING);
		} else if (item_type == "message") {
			_block_for_output(output_index, AIContentBlock::TEXT);
		}
	} else if (type == "response.output_text.delta" || type == "response.refusal.delta") {
		_append_text(_block_for_output(output_index, AIContentBlock::TEXT), data.get("delta", String()));
	} else if (type == "response.reasoning_summary_text.delta" || type == "response.reasoning_text.delta") {
		const int bi = _block_for_output(output_index, AIContentBlock::THINKING);
		_append_text(bi, data.get("delta", String()));
	} else if (type == "response.reasoning_summary_part.added") {
		const int bi = _block_for_output(output_index, AIContentBlock::THINKING);
		if (!blocks[bi].text.is_empty()) {
			_append_text(bi, "\n\n");
		}
	} else if (type == "response.function_call_arguments.delta") {
		if (!item_blocks.has(output_index)) {
			return;
		}
		const int bi = item_blocks[output_index];
		const String part = data.get("delta", String());
		tool_args[bi] += part;
		_emit_tool_use_delta(bi, part);
	} else if (type == "response.function_call_arguments.done") {
		if (item_blocks.has(output_index)) {
			tool_args[item_blocks[output_index]] = data.get("arguments", String());
		}
	} else if (type == "response.output_item.done") {
		const Dictionary item = data.get("item", Dictionary());
		const String item_type = item.get("type", "");
		if (item_type == "function_call") {
			const int bi = _block_for_output(output_index, AIContentBlock::TOOL_USE);
			if (blocks[bi].id.is_empty()) {
				blocks.write[bi].id = item.get("call_id", String());
				blocks.write[bi].name = item.get("name", String());
			}
			if (!tool_done.has(bi)) {
				tool_done[bi] = true;
				_finish_tool_use(bi, String(item.get("arguments", tool_args[bi])));
			}
		} else if (item_type == "reasoning") {
			const int bi = _block_for_output(output_index, AIContentBlock::THINKING);
			blocks.write[bi].opaque["item"] = item;
		}
	} else if (type == "response.completed") {
		_finish_response(data.get("response", Dictionary()), false);
	} else if (type == "response.incomplete") {
		_finish_response(data.get("response", Dictionary()), true);
	} else if (type == "response.failed") {
		const Dictionary response = data.get("response", Dictionary());
		Dictionary wrapped;
		wrapped["error"] = response.get("error", Dictionary());
		const String msg = _get_error_message(wrapped);
		_finish_error(msg.is_empty() ? String("The response failed.") : msg);
	} else if (type == "error") {
		// {"type": "error", "code": ..., "message": ...}
		String msg = data.get("message", String());
		if (msg.is_empty()) {
			msg = _get_error_message(data);
		}
		const Variant code = data.get("code", Variant());
		if (code.get_type() == Variant::STRING && !String(code).is_empty()) {
			msg = String(code) + ": " + msg;
		}
		_finish_error(msg.is_empty() ? String("The provider reported an error.") : msg);
	}
}
