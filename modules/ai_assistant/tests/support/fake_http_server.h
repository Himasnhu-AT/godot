/**************************************************************************/
/*  fake_http_server.h                                                    */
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

// Test helper (W0). A scripted HTTP/1.1 server on 127.0.0.1 (random port), polled on the test thread.
// Each accepted connection reads one request and answers with the next scripted response. Responses can be
// split into parts so streaming clients see the body arrive in pieces across polls.

#include "core/io/stream_peer_tcp.h"
#include "core/io/tcp_server.h"
#include "core/os/os.h"
#include "core/templates/list.h"

class FakeHTTPServer {
public:
	struct Response {
		int status = 200;
		Vector<String> headers; // e.g. "Content-Type: text/event-stream"
		Vector<String> body_parts; // Sent one per poll() call, so the client sees the body in pieces.
		bool chunked = false; // Use chunked transfer encoding (no Content-Length).
		bool close_early = false; // Drop the connection after the first body part.
	};

	struct Received {
		String request_line; // "POST /v1/messages HTTP/1.1"
		Vector<String> headers;
		String body;
	};

private:
	Ref<TCPServer> server;
	List<Response> script;
	struct Conn {
		Ref<StreamPeerTCP> peer;
		Vector<uint8_t> in;
		bool request_done = false;
		Response response;
		int next_part = -1; // -1: headers not sent yet.
		bool closed = false;
	};
	List<Conn> conns;
	Vector<Received> received;
	int port = 0;

	static int _find_header_end(const Vector<uint8_t> &p_buf) {
		for (int i = 3; i < p_buf.size(); i++) {
			if (p_buf[i - 3] == '\r' && p_buf[i - 2] == '\n' && p_buf[i - 1] == '\r' && p_buf[i] == '\n') {
				return i + 1;
			}
		}
		return -1;
	}

	void _send(Conn &c, const String &p_text) {
		const CharString utf8 = p_text.utf8();
		c.peer->put_data((const uint8_t *)utf8.get_data(), utf8.length());
	}

	void _try_parse(Conn &c) {
		const int header_end = _find_header_end(c.in);
		if (header_end < 0) {
			return;
		}
		String head;
		head.append_utf8((const char *)c.in.ptr(), header_end);
		const Vector<String> lines = head.split("\r\n", false);
		int content_length = 0;
		Received r;
		for (int i = 0; i < lines.size(); i++) {
			if (i == 0) {
				r.request_line = lines[i];
				continue;
			}
			r.headers.push_back(lines[i]);
			if (lines[i].to_lower().begins_with("content-length:")) {
				content_length = lines[i].get_slicec(':', 1).strip_edges().to_int();
			}
		}
		if (c.in.size() - header_end < content_length) {
			return;
		}
		r.body.append_utf8((const char *)c.in.ptr() + header_end, content_length);
		received.push_back(r);
		c.request_done = true;
		if (!script.is_empty()) {
			c.response = script.front()->get();
			script.pop_front();
		} else {
			c.response.status = 500;
			c.response.body_parts.push_back("{\"error\":\"no scripted response\"}");
		}
	}

public:
	Error start() {
		server.instantiate();
		for (int attempt = 0; attempt < 20; attempt++) {
			port = 20000 + (int)(OS::get_singleton()->get_ticks_usec() % 30000) + attempt;
			if (server->listen(port, IPAddress("127.0.0.1")) == OK) {
				return OK;
			}
		}
		return ERR_CANT_OPEN;
	}

	void stop() {
		for (Conn &c : conns) {
			c.peer->disconnect_from_host();
		}
		conns.clear();
		if (server.is_valid()) {
			server->stop();
		}
	}

	int get_port() const { return port; }
	String get_base_url() const { return "http://127.0.0.1:" + itos(port); }
	void add_response(const Response &p_response) { script.push_back(p_response); }
	const Vector<Received> &get_received() const { return received; }

	void poll() {
		while (server->is_connection_available()) {
			Conn c;
			c.peer = server->take_connection();
			conns.push_back(c);
		}
		for (Conn &c : conns) {
			if (c.closed) {
				continue;
			}
			c.peer->poll();
			if (!c.request_done) {
				const int avail = c.peer->get_available_bytes();
				if (avail > 0) {
					Vector<uint8_t> buf;
					buf.resize(avail);
					int got = 0;
					c.peer->get_partial_data(buf.ptrw(), avail, got);
					for (int i = 0; i < got; i++) {
						c.in.push_back(buf[i]);
					}
					_try_parse(c);
				}
				continue;
			}
			if (c.next_part == -1) {
				String head = "HTTP/1.1 " + itos(c.response.status) + " OK\r\n";
				for (const String &h : c.response.headers) {
					head += h + "\r\n";
				}
				if (c.response.chunked) {
					head += "Transfer-Encoding: chunked\r\n";
				} else {
					int len = 0;
					for (const String &part : c.response.body_parts) {
						len += part.utf8().length();
					}
					head += "Content-Length: " + itos(len) + "\r\n";
				}
				head += "Connection: close\r\n\r\n";
				_send(c, head);
				c.next_part = 0;
				continue;
			}
			if (c.next_part < c.response.body_parts.size()) {
				const String &part = c.response.body_parts[c.next_part];
				if (c.response.chunked) {
					_send(c, String::num_int64(part.utf8().length(), 16) + "\r\n" + part + "\r\n");
				} else {
					_send(c, part);
				}
				c.next_part++;
				if (c.response.close_early) {
					c.peer->disconnect_from_host();
					c.closed = true;
				}
				continue;
			}
			if (c.response.chunked) {
				_send(c, "0\r\n\r\n");
			}
			c.peer->disconnect_from_host();
			c.closed = true;
		}
	}

	~FakeHTTPServer() { stop(); }
};
