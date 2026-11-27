/**************************************************************************/
/*  ai_http_stream.h                                                      */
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

// FROZEN CONTRACT (milestone 1). Implementation owned by W1.
//
// One streaming HTTP(S) request built on HTTPClient. In threaded mode (default) a worker Thread drives the
// connection with a blocking HTTPClient; in non-threaded mode (tests) the caller drives it with poll().
// Either way, results are read on the caller's thread with drain().

#include "core/io/http_client.h"
#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "core/os/thread.h"
#include "core/templates/local_vector.h"
#include "core/templates/safe_refcount.h"

struct AIHttpRequest {
	String url; // http:// or https://
	HTTPClient::Method method = HTTPClient::METHOD_POST;
	Vector<String> headers; // "Name: value"
	String body;
	int timeout_ms = 300000; // Whole request, including streaming.
};

struct AIHttpEvent {
	enum Type {
		RESPONSE, // status, headers: the response has started.
		DATA, // data: a chunk of the body.
		DONE, // The body ended normally.
		FAILED, // error: connection / TLS / timeout failure. Always the last event.
	};
	Type type = DATA;
	int status = 0;
	PackedStringArray headers;
	PackedByteArray data;
	String error;
};

class AIHttpStream : public RefCounted {
	GDCLASS(AIHttpStream, RefCounted);

	Ref<HTTPClient> client;
	AIHttpRequest request;
	bool threaded = true;
	Thread thread;
	SafeFlag cancelled;
	SafeFlag active;
	Mutex mutex;
	LocalVector<AIHttpEvent> pending;

	// State machine (shared by both modes).
	enum Stage {
		STAGE_IDLE,
		STAGE_CONNECTING,
		STAGE_REQUESTING,
		STAGE_BODY,
		STAGE_DONE,
	};
	Stage stage = STAGE_IDLE;
	uint64_t start_usec = 0;
	String host;
	String path;
	int port = 0;
	bool use_tls = false;

	static void _thread_func(void *p_userdata);
	bool _step(); // Returns false when finished.
	void _push(const AIHttpEvent &p_event);
	void _fail(const String &p_error);

public:
	// Must be called before start().
	void set_threaded(bool p_threaded) { threaded = p_threaded; }
	Error start(const AIHttpRequest &p_request);
	// Non-threaded mode only: advances the request. No-op in threaded mode.
	void poll();
	// Moves every event received so far into r_events (appends).
	void drain(LocalVector<AIHttpEvent> &r_events);
	void cancel();
	bool is_active() const { return active.is_set(); }

	AIHttpStream();
	~AIHttpStream();
};
