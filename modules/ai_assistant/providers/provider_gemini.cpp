/**************************************************************************/
/*  provider_gemini.cpp                                                   */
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

#include "provider_gemini.h"

#include "core/templates/hash_map.h"
#include "core/templates/safe_refcount.h"

static const char *PROVIDER_TAG = "gemini";

// Gemini function calls may come without ids; synthesized ids must stay unique for the whole session because
// the agent keys tool results by id.
static SafeNumeric<uint64_t> synthesized_ids;

static Dictionary _sanitize(const Variant &p_schema, int p_depth) {
	Dictionary out;
	if (p_schema.get_type() != Variant::DICTIONARY || p_depth > 32) {
		return out;
	}
	const Dictionary in = p_schema;
	static const char *passthrough[] = { "format", "title", "description", "nullable", "minItems", "maxItems", "minimum", "maximum", "minLength", "maxLength", "minProperties", "maxProperties", "pattern", "propertyOrdering" };
	for (const char *key : passthrough) {
		if (in.has(key)) {
			out[key] = in[key];
		}
	}
	// "type" may be a list in JSON Schema (["string", "null"]).
	const Variant type = in.get("type", Variant());
	if (type.get_type() == Variant::ARRAY) {
		const Array types = type;
		for (int i = 0; i < types.size(); i++) {
			if (String(types[i]) == "null") {
				out["nullable"] = true;
			} else if (!out.has("type")) {
				out["type"] = types[i];
			}
		}
	} else if (type.get_type() == Variant::STRING) {
		out["type"] = type;
	}
	if (in.has("enum")) {
		Array values;
		const Array src = in["enum"];
		for (int i = 0; i < src.size(); i++) {
			values.push_back(String(src[i])); // Gemini only accepts string enums.
		}
		out["enum"] = values;
		out["type"] = "string";
	} else if (in.has("const")) {
		Array values;
		values.push_back(String(in["const"]));
		out["enum"] = values;
		out["type"] = "string";
	}
	if (in.get("properties", Variant()).get_type() == Variant::DICTIONARY) {
		const Dictionary props = in["properties"];
		Dictionary out_props;
		for (const KeyValue<Variant, Variant> &kv : props) {
			out_props[kv.key] = _sanitize(kv.value, p_depth + 1);
		}
		if (!out_props.is_empty()) {
			out["properties"] = out_props;
			const Array required = in.get("required", Array());
			Array out_required;
			for (int i = 0; i < required.size(); i++) {
				if (out_props.has(required[i])) {
					out_required.push_back(required[i]);
				}
			}
			if (!out_required.is_empty()) {
				out["required"] = out_required;
			}
		}
	}
	if (in.has("items")) {
		out["items"] = _sanitize(in["items"], p_depth + 1);
	}
	const Variant any_of = in.has("anyOf") ? in["anyOf"] : in.get("oneOf", Variant());
	if (any_of.get_type() == Variant::ARRAY) {
		Array out_any;
		const Array src = any_of;
		for (int i = 0; i < src.size(); i++) {
			const Dictionary d = src[i];
			if (String(d.get("type", "")) == "null") {
				out["nullable"] = true;
				continue;
			}
			out_any.push_back(_sanitize(d, p_depth + 1));
		}
		if (out_any.size() == 1 && !out.has("type")) {
			const Dictionary only = out_any[0];
			for (const KeyValue<Variant, Variant> &kv : only) {
				if (!out.has(kv.key)) {
					out[kv.key] = kv.value;
				}
			}
		} else if (!out_any.is_empty()) {
			out["anyOf"] = out_any;
		}
	}
	if (!out.has("type") && !out.has("anyOf")) {
		out["type"] = out.has("properties") ? "object" : (out.has("items") ? "array" : "string");
	}
	return out;
}

Dictionary AIProviderGemini::sanitize_schema(const Dictionary &p_schema) {
	return _sanitize(p_schema, 0);
}

static Dictionary _inline_data(const String &p_media_type, const String &p_data) {
	Dictionary blob;
	blob["mimeType"] = p_media_type.is_empty() ? String("image/png") : p_media_type;
	blob["data"] = p_data;
	Dictionary part;
	part["inlineData"] = blob;
	return part;
}

static String _signature(const AIContentBlock &p_block) {
	if (String(p_block.opaque.get("provider", String())) != PROVIDER_TAG) {
		return String();
	}
	return p_block.opaque.get("thought_signature", String());
}

Dictionary AIProviderGemini::build_body(const AIProviderConfig &p_config, const AIProviderRequest &p_request) {
	Dictionary body;
	if (!p_request.system.is_empty()) {
		Dictionary text;
		text["text"] = p_request.system;
		Array parts;
		parts.push_back(text);
		Dictionary sys;
		sys["parts"] = parts;
		body["systemInstruction"] = sys;
	}

	HashMap<String, String> tool_names; // tool_use id -> name, for functionResponse.
	HashMap<String, bool> tool_has_id;
	Array contents;
	for (const AIMessage &m : p_request.messages) {
		Array parts;
		for (const AIContentBlock &b : m.content) {
			Dictionary part;
			const String sig = _signature(b);
			switch (b.type) {
				case AIContentBlock::TEXT: {
					if (b.text.is_empty() && sig.is_empty()) {
						continue;
					}
					part["text"] = b.text;
				} break;
				case AIContentBlock::IMAGE: {
					part = _inline_data(b.media_type, b.data);
				} break;
				case AIContentBlock::THINKING: {
					// Thought text is not needed in the history, but a signature it carries is.
					if (sig.is_empty()) {
						continue;
					}
					part["text"] = b.text;
					part["thought"] = true;
				} break;
				case AIContentBlock::TOOL_USE: {
					Dictionary fc;
					fc["name"] = b.name;
					fc["args"] = b.input;
					const bool has_id = b.opaque.get("has_id", false);
					if (has_id) {
						fc["id"] = b.id;
					}
					tool_names[b.id] = b.name;
					tool_has_id[b.id] = has_id;
					part["functionCall"] = fc;
				} break;
				case AIContentBlock::TOOL_RESULT: {
					Dictionary response;
					if (b.is_error) {
						response["error"] = b.text;
					} else {
						response["output"] = b.text;
					}
					Dictionary fr;
					fr["name"] = tool_names.has(b.id) ? tool_names[b.id] : String("unknown_tool");
					if (tool_has_id.has(b.id) && tool_has_id[b.id]) {
						fr["id"] = b.id;
					}
					fr["response"] = response;
					part["functionResponse"] = fr;
					parts.push_back(part);
					for (int i = 0; i < b.images.size(); i++) {
						const Dictionary img = b.images[i];
						parts.push_back(_inline_data(img.get("media_type", "image/png"), img.get("data", String())));
					}
					continue;
				}
			}
			if (!sig.is_empty()) {
				part["thoughtSignature"] = sig;
			}
			parts.push_back(part);
		}
		if (parts.is_empty()) {
			continue;
		}
		Dictionary content;
		content["role"] = m.role == AIMessage::ROLE_ASSISTANT ? "model" : "user";
		content["parts"] = parts;
		contents.push_back(content);
	}
	body["contents"] = contents;

	if (!p_request.tools.is_empty()) {
		Array decls;
		for (const AIToolSpec &spec : p_request.tools) {
			Dictionary decl;
			decl["name"] = spec.name;
			decl["description"] = spec.description;
			const Dictionary params = sanitize_schema(object_schema(spec.input_schema));
			if (params.has("properties")) {
				decl["parameters"] = params;
			}
			decls.push_back(decl);
		}
		Dictionary tool;
		tool["functionDeclarations"] = decls;
		Array tools;
		tools.push_back(tool);
		body["tools"] = tools;
	}

	Dictionary gen;
	if (p_config.max_tokens > 0) {
		gen["maxOutputTokens"] = p_config.max_tokens;
	}
	if (p_config.temperature >= 0.0) {
		gen["temperature"] = p_config.temperature;
	}
	Dictionary thinking;
	if (bool(p_config.extra.get("include_thoughts", true))) {
		thinking["includeThoughts"] = true;
	}
	if (p_config.extra.has("thinking_budget")) {
		thinking["thinkingBudget"] = int(p_config.extra["thinking_budget"]);
	}
	if (p_config.extra.has("thinking_level")) {
		thinking["thinkingLevel"] = p_config.extra["thinking_level"];
	} else if (p_config.model.begins_with("gemini-4") && !p_config.extra.has("thinking_budget")) {
		// Gemini 4 models expect a thinking level.
		thinking["thinkingLevel"] = "MEDIUM";
	}
	if (!thinking.is_empty()) {
		gen["thinkingConfig"] = thinking;
	}
	if (!gen.is_empty()) {
		body["generationConfig"] = gen;
	}

	const Dictionary extra_body = p_config.extra.get("body", Dictionary());
	for (const KeyValue<Variant, Variant> &kv : extra_body) {
		body[kv.key] = kv.value;
	}
	return body;
}

String AIProviderGemini::map_finish_reason(const String &p_reason, bool p_has_tool_use) {
	if (p_has_tool_use) {
		return "tool_use";
	}
	if (p_reason == "STOP" || p_reason.is_empty()) {
		return "end_turn";
	}
	if (p_reason == "MAX_TOKENS") {
		return "max_tokens";
	}
	if (p_reason == "SAFETY" || p_reason == "RECITATION" || p_reason == "BLOCKLIST" || p_reason == "PROHIBITED_CONTENT" || p_reason == "SPII" || p_reason == "IMAGE_SAFETY") {
		return "refusal";
	}
	return p_reason.to_lower();
}

Error AIProviderGemini::_build_http_request(const AIProviderRequest &p_request, AIHttpRequest &r_request, String &r_error) {
	if (config.model.is_empty()) {
		r_error = "No model configured.";
		return ERR_UNCONFIGURED;
	}
	String model = config.model;
	if (model.begins_with("models/")) {
		model = model.substr(7);
	}
	r_request.url = _base_url() + "/models/" + model.uri_encode() + ":streamGenerateContent?alt=sse";
	r_request.method = HTTPClient::METHOD_POST;
	_add_common_headers(r_request.headers);
	if (!config.api_key.is_empty()) {
		r_request.headers.push_back("x-goog-api-key: " + config.api_key);
	}
	r_request.body = to_json(build_body(config, p_request));
	return OK;
}

void AIProviderGemini::_reset_stream_state() {
	open_text = -1;
	open_thinking = -1;
	finish_reason = String();
}

void AIProviderGemini::_on_body_end() {
	// Gemini has no terminal event: the last chunk carries finishReason.
	if (!finish_reason.is_empty()) {
		_finish_message(map_finish_reason(finish_reason, _has_tool_use()));
	}
}

void AIProviderGemini::_on_sse_event(const SSEEvent &p_event) {
	bool ok = false;
	const Dictionary data = parse_json_object(p_event.data, &ok);
	if (!ok) {
		return;
	}
	if (data.has("error")) {
		const String msg = _get_error_message(data);
		const Variant code = Dictionary(data.get("error", Dictionary())).get("code", Variant());
		_finish_error(msg.is_empty() ? String("The provider reported an error.") : msg, code.get_type() == Variant::INT ? int(code) : 0);
		return;
	}
	const Dictionary feedback = data.get("promptFeedback", Dictionary());
	if (feedback.has("blockReason")) {
		_finish_error("The prompt was blocked: " + String(feedback["blockReason"]));
		return;
	}
	if (data.get("usageMetadata", Variant()).get_type() == Variant::DICTIONARY) {
		const Dictionary meta = data["usageMetadata"];
		Dictionary u;
		u["input_tokens"] = int64_t(meta.get("promptTokenCount", 0));
		const int64_t thoughts = meta.get("thoughtsTokenCount", 0);
		u["output_tokens"] = int64_t(meta.get("candidatesTokenCount", 0)) + thoughts;
		if (thoughts > 0) {
			u["reasoning_tokens"] = thoughts;
		}
		if (meta.has("cachedContentTokenCount")) {
			u["cache_read_input_tokens"] = int64_t(meta["cachedContentTokenCount"]);
		}
		_merge_usage(u);
	}

	const Array candidates = data.get("candidates", Array());
	if (candidates.is_empty()) {
		return;
	}
	const Dictionary candidate = candidates[0];
	const Dictionary content = candidate.get("content", Dictionary());
	const Array parts = content.get("parts", Array());
	for (int i = 0; i < parts.size(); i++) {
		const Dictionary part = parts[i];
		const String sig = part.get("thoughtSignature", String());
		if (part.has("functionCall")) {
			const Dictionary fc = part["functionCall"];
			AIContentBlock b;
			b.type = AIContentBlock::TOOL_USE;
			b.name = fc.get("name", String());
			b.opaque["provider"] = PROVIDER_TAG;
			const String id = fc.get("id", String());
			if (id.is_empty()) {
				b.id = vformat("gemini_call_%d", (int64_t)synthesized_ids.increment());
			} else {
				b.id = id;
				b.opaque["has_id"] = true;
			}
			if (!sig.is_empty()) {
				b.opaque["thought_signature"] = sig;
			}
			const int bi = _add_block(b);
			open_text = -1;
			open_thinking = -1;
			_emit_tool_use_start(bi);
			const Dictionary args = fc.get("args", Dictionary());
			_emit_tool_use_delta(bi, to_json(args));
			_finish_tool_use(bi, args);
		} else if (part.has("text") || !sig.is_empty()) {
			const bool thought = part.get("thought", false);
			const String text = part.get("text", String());
			int &open = thought ? open_thinking : open_text;
			const AIContentBlock::Type type = thought ? AIContentBlock::THINKING : AIContentBlock::TEXT;
			if (open < 0 || open != blocks.size() - 1 || blocks[open].type != type) {
				AIContentBlock b;
				b.type = type;
				open = _add_block(b);
			}
			_append_text(open, text);
			if (!sig.is_empty()) {
				blocks.write[open].opaque["provider"] = PROVIDER_TAG;
				blocks.write[open].opaque["thought_signature"] = sig;
			}
		}
	}
	if (candidate.get("finishReason", Variant()).get_type() == Variant::STRING) {
		finish_reason = candidate["finishReason"];
	}
}
