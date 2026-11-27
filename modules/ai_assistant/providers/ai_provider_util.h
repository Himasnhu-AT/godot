/**************************************************************************/
/*  ai_provider_util.h                                                    */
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

// Shared plumbing for the streaming providers (W1): one AIHttpStream + SSEParser, HTTP error handling,
// assembly of the final assistant message and emission of normalized AIStreamEvents.

#include "../net/ai_http_stream.h"
#include "../net/sse_parser.h"
#include "ai_provider.h"

class AIStreamingProvider : public AIProvider {
	GDCLASS(AIStreamingProvider, AIProvider);

	Ref<AIHttpStream> http;
	SSEParser sse;
	int http_status = 0;
	bool http_error = false;
	PackedByteArray error_body;
	bool streaming = false;
	bool finished = false;
	LocalVector<AIStreamEvent> *out = nullptr;

	void _handle_http_event(const AIHttpEvent &p_event);
	void _drain_sse();
	void _finish_with_http_error();

protected:
	// Assembly of the current assistant message.
	Vector<AIContentBlock> blocks;
	Dictionary usage;

	// --- Subclass hooks ---
	// Fills r_request (url, headers, body). Return an error and set r_error to refuse the request.
	virtual Error _build_http_request(const AIProviderRequest &p_request, AIHttpRequest &r_request, String &r_error);
	// Clears the subclass parse state for a new stream.
	virtual void _reset_stream_state() {}
	virtual void _on_sse_event(const SSEEvent &p_event) {}
	// The body ended without a terminal event having been emitted. Subclasses whose wire format has no explicit
	// terminal event (Gemini) finish the message here; otherwise the stream is reported as truncated.
	virtual void _on_body_end() {}
	// Extracts a readable message from a provider error body (already parsed JSON).
	virtual String _get_error_message(const Variant &p_error_json) const;

	// --- Helpers for subclasses ---
	bool _is_finished() const { return finished; }
	void _emit(const AIStreamEvent &p_event);
	int _add_block(const AIContentBlock &p_block);
	// Appends to block p_index and emits TEXT_DELTA or THINKING_DELTA depending on its type.
	void _append_text(int p_index, const String &p_text);
	// Appends text to the last block when it has type p_type and is still open, else starts a new block.
	int _append_to_open_block(AIContentBlock::Type p_type, const String &p_text, int &r_open_index);
	void _emit_tool_use_start(int p_index);
	void _emit_tool_use_delta(int p_index, const String &p_partial_json);
	// Parses p_json (empty means {}), stores it as the block input and emits TOOL_USE_STOP.
	void _finish_tool_use(int p_index, const String &p_json);
	void _finish_tool_use(int p_index, const Dictionary &p_input);
	void _merge_usage(const Dictionary &p_usage);
	bool _has_tool_use() const;
	// Emits MESSAGE_STOP with the assembled message and ends the stream.
	void _finish_message(const String &p_stop_reason);
	// Emits ERROR and ends the stream. Key material is redacted.
	void _finish_error(const String &p_text, int p_http_status = 0);

	String _redact(const String &p_text) const;
	String _base_url() const; // config.base_url without trailing slashes.
	int _get_timeout_ms() const;
	// "Content-Type", "Accept" and the user headers from config.extra["headers"].
	void _add_common_headers(Vector<String> &r_headers) const;

public:
	static String to_json(const Variant &p_value);
	// Returns an empty Dictionary (and r_ok false) when p_json is not a JSON object.
	static Dictionary parse_json_object(const String &p_json, bool *r_ok = nullptr);
	// Ensures a tool input schema is an object schema.
	static Dictionary object_schema(const Dictionary &p_schema);

	virtual Error start_stream(const AIProviderRequest &p_request) override;
	virtual void poll(LocalVector<AIStreamEvent> &r_events) override;
	virtual void cancel() override;
	virtual bool is_streaming() const override { return streaming; }

	virtual ~AIStreamingProvider();
};
