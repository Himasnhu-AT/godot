/**************************************************************************/
/*  provider_openai_chat.h                                                */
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

// OpenAI Chat Completions (POST {base}/chat/completions, stream: true). Used for Kimi, OpenRouter, DeepSeek,
// Ollama and any OpenAI-compatible server.
//
// config.extra options:
// - "stream_usage" (bool, default true): send stream_options.include_usage (some servers reject it).
// - "max_tokens_field" (String, default "max_tokens"): e.g. "max_completion_tokens" for api.openai.com.
// - "reasoning_effort" (String): sent as is.
// - "send_reasoning_content" (bool, default true): send reasoning_content back on assistant messages
//   (Kimi and DeepSeek thinking modes need it for multi-step tool calling).
// - "body" (Dictionary): merged into the request body (server-specific options).

#include "ai_provider_util.h"

#include "core/templates/hash_map.h"

class AIProviderOpenAIChat : public AIStreamingProvider {
	GDCLASS(AIProviderOpenAIChat, AIStreamingProvider);

	HashMap<int, int> tool_blocks; // tool_calls[].index -> assembled block index.
	HashMap<int, String> tool_args; // Assembled block index -> streamed arguments.
	Vector<int> open_tools;
	int open_text = -1;
	int open_thinking = -1;
	String finish_reason;

	void _close_tool_calls();
	void _finalize();

protected:
	virtual Error _build_http_request(const AIProviderRequest &p_request, AIHttpRequest &r_request, String &r_error) override;
	virtual void _reset_stream_state() override;
	virtual void _on_sse_event(const SSEEvent &p_event) override;
	virtual void _on_body_end() override;

public:
	static Dictionary build_body(const AIProviderConfig &p_config, const AIProviderRequest &p_request);
	static String map_finish_reason(const String &p_reason, bool p_has_tool_use);
};
