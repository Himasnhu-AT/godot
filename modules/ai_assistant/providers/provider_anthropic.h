/**************************************************************************/
/*  provider_anthropic.h                                                  */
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

// Anthropic Messages API (POST {base}/v1/messages, stream: true).
//
// config.extra options:
// - "thinking" (Dictionary): sent as is, e.g. {"type": "adaptive", "display": "summarized"}. Current models think
//   by default and return signed thinking blocks (empty text unless display is "summarized").
// - "thinking_budget" (int): legacy {"type": "enabled", "budget_tokens": N} for older models.
// - "effort" (String): output_config.effort ("low" ... "max").
// - "prompt_cache" (bool, default true): cache breakpoints on system, tools and the last message.
// - "anthropic_version" (String, default "2023-06-01").

#include "ai_provider_util.h"

#include "core/templates/hash_map.h"

class AIProviderAnthropic : public AIStreamingProvider {
	GDCLASS(AIProviderAnthropic, AIStreamingProvider);

	HashMap<int, int> block_map; // Anthropic content block index -> assembled block index.
	HashMap<int, String> partial_json; // Assembled block index -> streamed tool input JSON.
	String stop_reason;

protected:
	virtual Error _build_http_request(const AIProviderRequest &p_request, AIHttpRequest &r_request, String &r_error) override;
	virtual void _reset_stream_state() override;
	virtual void _on_sse_event(const SSEEvent &p_event) override;

public:
	static Dictionary build_body(const AIProviderConfig &p_config, const AIProviderRequest &p_request);
	static Dictionary convert_usage(const Dictionary &p_usage);
};
