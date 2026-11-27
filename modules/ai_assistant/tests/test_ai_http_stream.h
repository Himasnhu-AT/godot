/**************************************************************************/
/*  test_ai_http_stream.h                                                 */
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

#include "../net/ai_http_stream.h"
#include "../net/sse_parser.h"
#include "support/ai_sse_fixtures.h"
#include "support/fake_http_server.h"

#include "core/os/os.h"
#include "tests/test_macros.h"

namespace TestAIHttpStream {

// Polls the server and a non-threaded stream alternately until the stream ends.
static void run_stream(FakeHTTPServer &p_server, const Ref<AIHttpStream> &p_stream, LocalVector<AIHttpEvent> &r_events, bool p_poll_server = true) {
	for (int i = 0; i < 20000 && p_stream->is_active(); i++) {
		if (p_poll_server) {
			p_server.poll();
		}
		p_stream->poll();
		p_stream->drain(r_events);
		OS::get_singleton()->delay_usec(200);
	}
	p_stream->drain(r_events);
}

static String body_of(const LocalVector<AIHttpEvent> &p_events) {
	PackedByteArray bytes;
	for (const AIHttpEvent &ev : p_events) {
		if (ev.type == AIHttpEvent::DATA) {
			bytes.append_array(ev.data);
		}
	}
	String s;
	s.append_utf8((const char *)bytes.ptr(), bytes.size());
	return s;
}

static int count_of(const LocalVector<AIHttpEvent> &p_events, AIHttpEvent::Type p_type) {
	int n = 0;
	for (const AIHttpEvent &ev : p_events) {
		n += ev.type == p_type ? 1 : 0;
	}
	return n;
}

static AIHttpRequest make_request(const FakeHTTPServer &p_server, const String &p_path = "/v1/stream") {
	AIHttpRequest req;
	req.url = p_server.get_base_url() + p_path;
	req.method = HTTPClient::METHOD_POST;
	req.headers.push_back("Content-Type: application/json");
	req.headers.push_back("X-Test: yes");
	req.body = U"{\"hello\":\"wörld\"}";
	req.timeout_ms = 10000;
	return req;
}

static FakeHTTPServer::Response make_response(bool p_chunked) {
	FakeHTTPServer::Response r;
	r.status = 200;
	r.headers.push_back("Content-Type: text/event-stream");
	r.body_parts.push_back("data: one\n\n");
	r.body_parts.push_back("data: tw");
	r.body_parts.push_back(U"o ✓\n\n");
	r.chunked = p_chunked;
	return r;
}

// --- SSE parser ---

static void collect(SSEParser &p_parser, Vector<SSEEvent> &r_events) {
	while (p_parser.has_event()) {
		r_events.push_back(p_parser.pop_event());
	}
}

static Vector<SSEEvent> parse_in_two(const CharString &p_bytes, int p_split) {
	SSEParser parser;
	Vector<SSEEvent> events;
	parser.feed((const uint8_t *)p_bytes.get_data(), p_split);
	collect(parser, events);
	parser.feed((const uint8_t *)p_bytes.get_data() + p_split, p_bytes.length() - p_split);
	collect(parser, events);
	parser.finish();
	collect(parser, events);
	return events;
}

TEST_CASE("[AI][SSE] Fixture fed with every split point gives the same events as a single feed") {
	// Arrange
	const String fixture = String(AISSEFixtures::ANTHROPIC_TOOLS).replace("\n", "\r\n") + String(U"id: 7\rdata: multi\rdata: line ✓\r\r: comment\n");
	const CharString bytes = fixture.utf8();
	const Vector<SSEEvent> reference = parse_in_two(bytes, bytes.length());

	// Act
	int mismatches = 0;
	for (int split = 0; split <= bytes.length(); split++) {
		const Vector<SSEEvent> events = parse_in_two(bytes, split);
		bool same = events.size() == reference.size();
		for (int i = 0; same && i < events.size(); i++) {
			same = events[i].event == reference[i].event && events[i].data == reference[i].data && events[i].id == reference[i].id;
		}
		mismatches += same ? 0 : 1;
	}

	// Assert
	CHECK(reference.size() == 16);
	CHECK(reference[0].event == "message_start");
	CHECK(reference[reference.size() - 1].data == U"multi\nline ✓");
	CHECK(reference[reference.size() - 1].id == "7");
	CHECK(reference[reference.size() - 1].event == "message");
	CHECK(mismatches == 0);
}

TEST_CASE("[AI][SSE] Comments, unknown fields and events without data dispatch nothing") {
	// Arrange
	SSEParser parser;
	const char *text = ": keep-alive\n\nretry: 100\nfoo: bar\n\nevent: ping\n\ndata\n\n";

	// Act
	parser.feed((const uint8_t *)text, strlen(text));

	// Assert
	REQUIRE(parser.has_event());
	const SSEEvent ev = parser.pop_event();
	CHECK(ev.data == ""); // A bare "data" line is an empty data field.
	CHECK_FALSE(parser.has_event());
}

// --- AIHttpStream ---

TEST_CASE("[AI][HttpStream] Content-Length response arrives as RESPONSE, DATA and DONE") {
	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	server.add_response(make_response(false));
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	LocalVector<AIHttpEvent> events;

	// Act
	REQUIRE(stream->start(make_request(server)) == OK);
	run_stream(server, stream, events);

	// Assert
	REQUIRE(events.size() >= 3);
	CHECK(events[0].type == AIHttpEvent::RESPONSE);
	CHECK(events[0].status == 200);
	CHECK(events[0].headers.has("Content-Type: text/event-stream"));
	CHECK(count_of(events, AIHttpEvent::RESPONSE) == 1);
	CHECK(body_of(events) == U"data: one\n\ndata: two ✓\n\n");
	CHECK(events[events.size() - 1].type == AIHttpEvent::DONE);
	CHECK_FALSE(stream->is_active());
}

TEST_CASE("[AI][HttpStream] Request line, headers and UTF-8 body reach the server") {
	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	server.add_response(make_response(false));
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	LocalVector<AIHttpEvent> events;

	// Act
	REQUIRE(stream->start(make_request(server, "/v1/stream?x=1")) == OK);
	run_stream(server, stream, events);

	// Assert
	REQUIRE(server.get_received().size() == 1);
	const FakeHTTPServer::Received &r = server.get_received()[0];
	CHECK(r.request_line == "POST /v1/stream?x=1 HTTP/1.1");
	CHECK(r.headers.has("X-Test: yes"));
	CHECK(r.body == U"{\"hello\":\"wörld\"}");
}

TEST_CASE("[AI][HttpStream] Chunked response is decoded and ends with DONE") {
	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	server.add_response(make_response(true));
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	LocalVector<AIHttpEvent> events;

	// Act
	REQUIRE(stream->start(make_request(server)) == OK);
	run_stream(server, stream, events);

	// Assert
	REQUIRE(events.size() >= 3);
	CHECK(events[0].type == AIHttpEvent::RESPONSE);
	CHECK(body_of(events) == U"data: one\n\ndata: two ✓\n\n");
	CHECK(events[events.size() - 1].type == AIHttpEvent::DONE);
}

TEST_CASE("[AI][HttpStream] Connection closed before the body ends gives FAILED") {
	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	FakeHTTPServer::Response r = make_response(false);
	r.close_early = true;
	server.add_response(r);
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	LocalVector<AIHttpEvent> events;

	// Act
	REQUIRE(stream->start(make_request(server)) == OK);
	run_stream(server, stream, events);

	// Assert
	REQUIRE(events.size() >= 2);
	CHECK(events[0].type == AIHttpEvent::RESPONSE);
	CHECK(count_of(events, AIHttpEvent::DONE) == 0);
	CHECK(events[events.size() - 1].type == AIHttpEvent::FAILED);
	CHECK_FALSE(stream->is_active());
}

TEST_CASE("[AI][HttpStream] Chunked body cut before the last chunk gives FAILED") {
	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	FakeHTTPServer::Response r = make_response(true);
	r.close_early = true;
	server.add_response(r);
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	LocalVector<AIHttpEvent> events;

	// Act
	REQUIRE(stream->start(make_request(server)) == OK);
	run_stream(server, stream, events);

	// Assert
	REQUIRE(events.size() >= 2);
	CHECK(body_of(events) == "data: one\n\n");
	CHECK(events[events.size() - 1].type == AIHttpEvent::FAILED);
}

TEST_CASE("[AI][HttpStream] 404 response reports the status and body, then DONE") {
	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	FakeHTTPServer::Response r;
	r.status = 404;
	r.headers.push_back("Content-Type: application/json");
	r.body_parts.push_back("{\"error\":\"not found\"}");
	server.add_response(r);
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	LocalVector<AIHttpEvent> events;

	// Act
	REQUIRE(stream->start(make_request(server)) == OK);
	run_stream(server, stream, events);

	// Assert
	REQUIRE(events.size() >= 2);
	CHECK(events[0].type == AIHttpEvent::RESPONSE);
	CHECK(events[0].status == 404);
	CHECK(body_of(events) == "{\"error\":\"not found\"}");
	CHECK(events[events.size() - 1].type == AIHttpEvent::DONE);
}

TEST_CASE("[AI][HttpStream] Refused connection gives a single FAILED event") {
	// Arrange: a port that was just released.
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	const AIHttpRequest req = make_request(server);
	server.stop();
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	LocalVector<AIHttpEvent> events;

	// Act
	stream->start(req);
	run_stream(server, stream, events, false);

	// Assert
	REQUIRE(events.size() == 1);
	CHECK(events[0].type == AIHttpEvent::FAILED);
	CHECK_FALSE(events[0].error.is_empty());
}

TEST_CASE("[AI][HttpStream] Server that never answers times out with FAILED") {
	// Arrange: the server is never polled, so it never answers.
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	AIHttpRequest req = make_request(server);
	req.timeout_ms = 100;
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	LocalVector<AIHttpEvent> events;

	// Act
	REQUIRE(stream->start(req) == OK);
	run_stream(server, stream, events, false);

	// Assert
	REQUIRE(events.size() == 1);
	CHECK(events[0].type == AIHttpEvent::FAILED);
	CHECK(events[0].error.contains("timed out"));
}

TEST_CASE("[AI][HttpStream] Cancel ends an open request with FAILED") {
	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	LocalVector<AIHttpEvent> events;
	REQUIRE(stream->start(make_request(server)) == OK);
	stream->poll();

	// Act
	stream->cancel();
	run_stream(server, stream, events, false);

	// Assert
	REQUIRE(events.size() >= 1);
	CHECK(events[events.size() - 1].type == AIHttpEvent::FAILED);
	CHECK(events[events.size() - 1].error.contains("cancelled"));
	CHECK_FALSE(stream->is_active());
}

TEST_CASE("[AI][HttpStream] Threaded stream delivers the same body as the polled one") {
	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	server.add_response(make_response(true));
	Ref<AIHttpStream> stream;
	stream.instantiate();
	LocalVector<AIHttpEvent> events;

	// Act
	REQUIRE(stream->start(make_request(server)) == OK);
	for (int i = 0; i < 20000 && stream->is_active(); i++) {
		server.poll();
		stream->drain(events);
		OS::get_singleton()->delay_usec(200);
	}
	stream->drain(events);

	// Assert
	REQUIRE(events.size() >= 3);
	CHECK(events[0].type == AIHttpEvent::RESPONSE);
	CHECK(body_of(events) == U"data: one\n\ndata: two ✓\n\n");
	CHECK(events[events.size() - 1].type == AIHttpEvent::DONE);
}

TEST_CASE("[AI][HttpStream] Destroying a threaded stream mid-request joins its thread") {
	// Arrange: the server is never polled, so the worker stays busy.
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	Ref<AIHttpStream> stream;
	stream.instantiate();
	REQUIRE(stream->start(make_request(server)) == OK);
	const uint64_t begin = OS::get_singleton()->get_ticks_msec();

	// Act
	stream.unref();

	// Assert: the destructor returned promptly (it would hang if the worker ignored cancel()).
	CHECK(OS::get_singleton()->get_ticks_msec() - begin < 2000);
}

TEST_CASE("[AI][HttpStream] Invalid URL fails without connecting") {
	// Arrange
	Ref<AIHttpStream> stream;
	stream.instantiate();
	stream->set_threaded(false);
	AIHttpRequest req;
	req.url = "ftp://example.com/x";
	LocalVector<AIHttpEvent> events;

	// Act
	const Error err = stream->start(req);
	stream->drain(events);

	// Assert
	CHECK(err != OK);
	REQUIRE(events.size() == 1);
	CHECK(events[0].type == AIHttpEvent::FAILED);
}

} // namespace TestAIHttpStream
