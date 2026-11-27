/**************************************************************************/
/*  ai_provider.h                                                         */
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

// FROZEN CONTRACT (milestone 1). Implementations owned by W1.

#include "../core/ai_types.h"

#include "core/object/ref_counted.h"
#include "core/templates/local_vector.h"

struct AIProviderConfig {
	String id; // Preset id ("anthropic", "kimi", ...).
	String api; // AI_API_*.
	String base_url;
	String model;
	String api_key; // Never logged.
	int max_tokens = 8192;
	double temperature = -1.0; // < 0: provider default.
	Dictionary extra; // Provider-specific options (e.g. "thinking_budget", "reasoning_effort", "headers").
};

struct AIProviderRequest {
	String system;
	Vector<AIMessage> messages;
	Vector<AIToolSpec> tools;
};

// A streaming chat-completion client for one wire format. Single request at a time.
// All methods are called on one thread (the main thread in the editor).
class AIProvider : public RefCounted {
	GDCLASS(AIProvider, RefCounted);

protected:
	AIProviderConfig config;
	bool threaded_transport = true;

public:
	virtual void configure(const AIProviderConfig &p_config) { config = p_config; }
	const AIProviderConfig &get_config() const { return config; }
	// Tests drive the HTTP transport on the calling thread.
	void set_threaded_transport(bool p_threaded) { threaded_transport = p_threaded; }

	virtual Error start_stream(const AIProviderRequest &p_request) { return ERR_UNAVAILABLE; }
	// Non-blocking. Appends normalized events. After MESSAGE_STOP or ERROR the stream is over.
	virtual void poll(LocalVector<AIStreamEvent> &r_events) {}
	virtual void cancel() {}
	virtual bool is_streaming() const { return false; }
};

class AIProviderFactory {
public:
	// p_api: AI_API_*. Returns null for an unknown api.
	static Ref<AIProvider> create(const String &p_api);
	// Builds a configured provider from a preset id plus editor settings and AICredentials.
	// Returns null and sets r_error when the provider is unknown or has no key.
	static Ref<AIProvider> create_from_settings(const String &p_provider_id, const String &p_model_override, String *r_error);
};
