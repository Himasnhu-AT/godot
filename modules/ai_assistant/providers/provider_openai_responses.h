/**************************************************************************/
/*  provider_openai_responses.h                                           */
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

// OpenAI Responses API (POST {base}/responses, stream: true, store: false).
//
// config.extra options: "reasoning_effort" (String), "reasoning_summary" (String, default "auto" when
// reasoning_effort is set), "include_encrypted_reasoning" (bool, default true: reasoning items round-trip
// statelessly), "body" (Dictionary merged into the request).

#include "ai_provider_util.h"

#include "core/templates/hash_map.h"

class AIProviderOpenAIResponses : public AIStreamingProvider {
	GDCLASS(AIProviderOpenAIResponses, AIStreamingProvider);

	HashMap<int, int> item_blocks; // output_index -> assembled block index.
	HashMap<int, String> tool_args; // Assembled block index -> streamed arguments.
	HashMap<int, bool> tool_done;

	int _block_for_output(int p_output_index, AIContentBlock::Type p_type);
	void _finish_response(const Dictionary &p_response, bool p_incomplete);

protected:
	virtual Error _build_http_request(const AIProviderRequest &p_request, AIHttpRequest &r_request, String &r_error) override;
	virtual void _reset_stream_state() override;
	virtual void _on_sse_event(const SSEEvent &p_event) override;

public:
	static Dictionary build_body(const AIProviderConfig &p_config, const AIProviderRequest &p_request);
};
