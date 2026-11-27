/**************************************************************************/
/*  ai_provider_harness.h                                                 */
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

// Test helper (W1): drives a provider against FakeHTTPServer on the test thread.

#include "../../core/ai_settings.h"
#include "../../providers/ai_provider.h"
#include "fake_http_server.h"

#include "core/io/json.h"
#include "core/os/os.h"

namespace AIProviderTestUtil {

// A fake key; tests only check that the header carrying it is present.
static const char *TEST_KEY = "test-key-0123456789";

// Splits p_text into parts of p_size characters so the client sees events cut at arbitrary points.
inline Vector<String> split_parts(const String &p_text, int p_size) {
	Vector<String> parts;
	for (int i = 0; i < p_text.length(); i += p_size) {
		parts.push_back(p_text.substr(i, p_size));
	}
	return parts;
}

inline FakeHTTPServer::Response sse_response(const String &p_body, int p_part_size = 61, bool p_chunked = true) {
	FakeHTTPServer::Response r;
	r.status = 200;
	r.headers.push_back("Content-Type: text/event-stream");
	r.body_parts = split_parts(p_body, p_part_size);
	r.chunked = p_chunked;
	return r;
}

inline FakeHTTPServer::Response json_response(int p_status, const String &p_body) {
	FakeHTTPServer::Response r;
	r.status = p_status;
	r.headers.push_back("Content-Type: application/json");
	r.body_parts.push_back(p_body);
	return r;
}

struct ProviderHarness {
	FakeHTTPServer server;
	Ref<AIProvider> provider;
	LocalVector<AIStreamEvent> events;
	Error server_error = FAILED;

	explicit ProviderHarness(const String &p_api, const Dictionary &p_extra = Dictionary()) {
		server_error = server.start();
		provider = AIProviderFactory::create(p_api);
		if (provider.is_null()) {
			return;
		}
		AIProviderConfig cfg;
		cfg.id = "test";
		cfg.api = p_api;
		cfg.base_url = server.get_base_url();
		cfg.model = "test-model";
		cfg.api_key = TEST_KEY;
		cfg.max_tokens = 1024;
		cfg.extra = p_extra;
		provider->configure(cfg);
		provider->set_threaded_transport(false);
	}

	bool is_ready() const { return server_error == OK && provider.is_valid(); }

	static AIProviderRequest default_request() {
		AIProviderRequest req;
		req.system = "You are a test.";
		req.messages.push_back(AIMessage::make_user_text("Say hello."));
		AIToolSpec echo;
		echo.name = "echo";
		echo.description = "Returns its input.";
		Dictionary text_prop;
		text_prop["type"] = "string";
		Dictionary props;
		props["text"] = text_prop;
		Array required;
		required.push_back("text");
		echo.input_schema["type"] = "object";
		echo.input_schema["properties"] = props;
		echo.input_schema["required"] = required;
		req.tools.push_back(echo);
		return req;
	}

	// Polls server and provider alternately until the stream ends (or a generous iteration cap).
	Error run(const AIProviderRequest &p_request = default_request()) {
		const Error err = provider->start_stream(p_request);
		if (err != OK) {
			return err;
		}
		for (int i = 0; i < 20000 && provider->is_streaming(); i++) {
			server.poll();
			provider->poll(events);
			if (provider->is_streaming()) {
				OS::get_singleton()->delay_usec(200);
			}
		}
		return provider->is_streaming() ? ERR_TIMEOUT : OK;
	}

	int count(AIStreamEvent::Type p_type) const {
		int n = 0;
		for (const AIStreamEvent &ev : events) {
			n += ev.type == p_type ? 1 : 0;
		}
		return n;
	}

	// The p_nth event of p_type, or null.
	const AIStreamEvent *find(AIStreamEvent::Type p_type, int p_nth = 0) const {
		for (const AIStreamEvent &ev : events) {
			if (ev.type == p_type && p_nth-- == 0) {
				return &ev;
			}
		}
		return nullptr;
	}

	const AIStreamEvent *last() const { return events.is_empty() ? nullptr : &events[events.size() - 1]; }

	String streamed_text(AIStreamEvent::Type p_type = AIStreamEvent::TEXT_DELTA) const {
		String s;
		for (const AIStreamEvent &ev : events) {
			if (ev.type == p_type) {
				s += ev.text;
			}
		}
		return s;
	}

	AIMessage final_message() const {
		const AIStreamEvent *stop = find(AIStreamEvent::MESSAGE_STOP);
		return stop ? AIMessage::from_dict(stop->message) : AIMessage();
	}

	bool has_request() const { return server.get_received().size() > 0; }
	const FakeHTTPServer::Received &request() const { return server.get_received()[0]; }

	Dictionary request_json() const {
		if (!has_request()) {
			return Dictionary();
		}
		return JSON::parse_string(request().body);
	}

	// Header presence only: values (keys) are never compared or printed.
	bool has_header(const String &p_name) const {
		if (!has_request()) {
			return false;
		}
		const String prefix = p_name.to_lower() + ":";
		for (const String &h : request().headers) {
			if (h.to_lower().begins_with(prefix) && h.length() > prefix.length() + 1) {
				return true;
			}
		}
		return false;
	}
};

} // namespace AIProviderTestUtil
