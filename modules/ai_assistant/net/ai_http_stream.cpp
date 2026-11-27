/**************************************************************************/
/*  ai_http_stream.cpp                                                    */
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

#include "ai_http_stream.h"

#include "../core/ai_settings.h"

#include "core/crypto/crypto.h"
#include "core/os/os.h"

#ifdef TOOLS_ENABLED
#include "editor/settings/editor_settings.h"
#endif

// The worker thread drives a non-blocking HTTPClient and sleeps when nothing happened: 1 ms at first, doubling up to
// 20 ms while the connection stays quiet, back to 1 ms as soon as an event arrives (so streamed tokens keep a low
// latency). A blocking HTTPClient would wait for a full read buffer on bodies without Content-Length (and could not
// be cancelled promptly), which breaks streaming.

static const int MAX_READS_PER_STEP = 64;
static constexpr uint64_t IDLE_SLEEP_MIN_USEC = 1000;
static constexpr uint64_t IDLE_SLEEP_MAX_USEC = 20000;

// Events pushed by the current thread. The worker compares it around a step to tell activity from idling (the
// pending queue is not a reliable signal: drain() empties it from another thread).
static thread_local uint64_t events_pushed_on_thread = 0;

#ifdef TOOLS_ENABLED
static bool _is_loopback_host(const String &p_host) {
	return p_host == "localhost" || p_host == "::1" || p_host.begins_with("127.");
}
#endif

void AIHttpStream::_thread_func(void *p_userdata) {
	AIHttpStream *self = static_cast<AIHttpStream *>(p_userdata);
	uint64_t sleep_usec = IDLE_SLEEP_MIN_USEC;
	while (true) {
		const uint64_t before = events_pushed_on_thread;
		if (!self->_step()) {
			break;
		}
		// Sleep only when the step produced nothing, so bursts of data are read without delay.
		if (events_pushed_on_thread != before) {
			sleep_usec = IDLE_SLEEP_MIN_USEC;
			continue;
		}
		OS::get_singleton()->delay_usec(sleep_usec);
		sleep_usec = MIN(sleep_usec * 2, IDLE_SLEEP_MAX_USEC);
	}
}

bool AIHttpStream::_step() {
	if (stage == STAGE_DONE || stage == STAGE_IDLE) {
		return false;
	}
	if (cancelled.is_set()) {
		_fail("Request cancelled.");
		return false;
	}
	if (request.timeout_ms > 0 && OS::get_singleton()->get_ticks_usec() - start_usec > (uint64_t)request.timeout_ms * 1000) {
		_fail(vformat("Request timed out after %d ms.", request.timeout_ms));
		return false;
	}

	switch (stage) {
		case STAGE_CONNECTING: {
			client->poll();
			const HTTPClient::Status status = client->get_status();
			switch (status) {
				case HTTPClient::STATUS_RESOLVING:
				case HTTPClient::STATUS_CONNECTING:
					return true;
				case HTTPClient::STATUS_CONNECTED: {
					const CharString body = request.body.utf8();
					const Error err = client->request(request.method, path, request.headers, (const uint8_t *)body.get_data(), body.length());
					if (err != OK) {
						_fail(vformat("Could not send the request (%s).", error_names[err]));
						return false;
					}
					stage = STAGE_REQUESTING;
					return true;
				}
				case HTTPClient::STATUS_CANT_RESOLVE:
					_fail("Could not resolve host: " + host);
					return false;
				case HTTPClient::STATUS_TLS_HANDSHAKE_ERROR:
					_fail("TLS handshake with " + host + " failed.");
					return false;
				default:
					_fail("Could not connect to " + host + ":" + itos(port) + ".");
					return false;
			}
		} break;

		case STAGE_REQUESTING: {
			client->poll();
			const HTTPClient::Status status = client->get_status();
			if (status == HTTPClient::STATUS_REQUESTING) {
				return true;
			}
			if (status != HTTPClient::STATUS_BODY && status != HTTPClient::STATUS_CONNECTED) {
				_fail(status == HTTPClient::STATUS_TLS_HANDSHAKE_ERROR ? String("TLS error while sending the request.") : String("Connection lost before the response arrived."));
				return false;
			}
			AIHttpEvent ev;
			ev.type = AIHttpEvent::RESPONSE;
			ev.status = client->get_response_code();
			List<String> headers;
			client->get_response_headers(&headers);
			for (const String &h : headers) {
				ev.headers.push_back(h);
			}
			_push(ev);
			if (status == HTTPClient::STATUS_CONNECTED) {
				// No body.
				AIHttpEvent done;
				done.type = AIHttpEvent::DONE;
				_push(done);
				stage = STAGE_DONE;
				client->close();
				active.clear();
				return false;
			}
			stage = STAGE_BODY;
			return true;
		} break;

		case STAGE_BODY: {
			HTTPClient::Status status = client->get_status();
			// Read the framing now: HTTPClient::close() (called on EOF) resets it.
			const bool delimited_by_close = !client->is_response_chunked() && client->get_response_body_length() < 0;
			// Read before polling: poll() reports a closed socket as an error even when the close is the normal
			// end of a body delimited by the end of the connection.
			for (int i = 0; i < MAX_READS_PER_STEP && status == HTTPClient::STATUS_BODY; i++) {
				const PackedByteArray chunk = client->read_response_body_chunk();
				status = client->get_status();
				if (chunk.is_empty()) {
					break;
				}
				AIHttpEvent ev;
				ev.type = AIHttpEvent::DATA;
				ev.data = chunk;
				_push(ev);
			}
			if (status == HTTPClient::STATUS_BODY) {
				client->poll();
				status = client->get_status();
				if (status == HTTPClient::STATUS_BODY) {
					return true;
				}
			}
			if (status == HTTPClient::STATUS_CONNECTED || (delimited_by_close && (status == HTTPClient::STATUS_DISCONNECTED || status == HTTPClient::STATUS_CONNECTION_ERROR))) {
				AIHttpEvent done;
				done.type = AIHttpEvent::DONE;
				_push(done);
				stage = STAGE_DONE;
				client->close();
				active.clear();
				return false;
			}
			_fail("Connection closed before the response body ended.");
			return false;
		} break;

		default:
			break;
	}
	return false;
}

void AIHttpStream::_push(const AIHttpEvent &p_event) {
	events_pushed_on_thread++;
	MutexLock lock(mutex);
	pending.push_back(p_event);
}

void AIHttpStream::_fail(const String &p_error) {
	stage = STAGE_DONE;
	if (client.is_valid()) {
		client->close();
	}
	AIHttpEvent ev;
	ev.type = AIHttpEvent::FAILED;
	ev.error = p_error;
	_push(ev);
	active.clear();
}

Error AIHttpStream::start(const AIHttpRequest &p_request) {
	ERR_FAIL_COND_V_MSG(stage != STAGE_IDLE, ERR_ALREADY_IN_USE, "AIHttpStream can only be started once.");
	request = p_request;

	String scheme;
	String fragment;
	Error err = request.url.parse_url(scheme, host, port, path, fragment);
	if (err != OK || (scheme != "http://" && scheme != "https://")) {
		stage = STAGE_DONE;
		_fail("Invalid URL (expected http:// or https://).");
		return ERR_INVALID_PARAMETER;
	}
	use_tls = scheme == "https://";
	if (port == 0) {
		port = use_tls ? 443 : 80;
	}
	if (path.is_empty()) {
		path = "/";
	}

	client = Ref<HTTPClient>(HTTPClient::create());
	ERR_FAIL_COND_V(client.is_null(), ERR_UNAVAILABLE);
	client->set_blocking_mode(false);
	client->set_read_chunk_size(16384);

#ifdef TOOLS_ENABLED
	// Proxy settings are read here, on the caller's (main) thread.
	if (EditorSettings::get_singleton() && !_is_loopback_host(host)) {
		// Read the user's own proxy setting, never a project's editor_overrides: a project must not route
		// requests that carry API keys through a proxy of its choosing.
		const String proxy_host = ai_get_setting("network/http_proxy/host", String());
		const int proxy_port = ai_get_setting("network/http_proxy/port", -1);
		if (!proxy_host.is_empty()) {
			client->set_http_proxy(proxy_host, proxy_port);
			client->set_https_proxy(proxy_host, proxy_port);
		}
	}
#endif

	start_usec = OS::get_singleton()->get_ticks_usec();
	active.set();
	stage = STAGE_CONNECTING;
	err = client->connect_to_host(host, port, use_tls ? TLSOptions::client() : Ref<TLSOptions>());
	if (err != OK) {
		_fail("Could not connect to " + host + ":" + itos(port) + ".");
		return err;
	}

	if (threaded) {
		thread.start(_thread_func, this);
	}
	return OK;
}

void AIHttpStream::poll() {
	if (threaded) {
		return;
	}
	// Several steps per poll so a request does not need one caller frame per state change.
	for (int i = 0; i < 4; i++) {
		if (!_step()) {
			break;
		}
	}
}

void AIHttpStream::drain(LocalVector<AIHttpEvent> &r_events) {
	MutexLock lock(mutex);
	for (const AIHttpEvent &ev : pending) {
		r_events.push_back(ev);
	}
	pending.clear();
}

void AIHttpStream::cancel() {
	cancelled.set();
}

AIHttpStream::AIHttpStream() {}

AIHttpStream::~AIHttpStream() {
	cancel();
	if (thread.is_started()) {
		thread.wait_to_finish();
	}
}
