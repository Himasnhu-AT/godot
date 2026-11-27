/**************************************************************************/
/*  http_server_lite.h                                                    */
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

// Owned by W3. A small non-blocking HTTP/1.1 server for the MCP endpoint.
// Bound to 127.0.0.1 only, polled from the main thread with a time budget. Supports keep-alive, full responses
// with Content-Length and long-lived chunked streams (text/event-stream). Request bodies must use
// Content-Length (chunked request bodies are rejected with 411).

#include "core/io/stream_peer_tcp.h"
#include "core/io/tcp_server.h"
#include "core/templates/hash_map.h"
#include "core/templates/list.h"
#include "core/templates/vector.h"

struct HTTPLiteRequest {
	int connection_id = 0;
	String method; // "GET", "POST", ...
	String target; // Raw request target, e.g. "/mcp?x=1".
	String path; // Target without the query string.
	String version; // "HTTP/1.1".
	HashMap<String, String> headers; // Lower-case names. Repeated headers are joined with ", ".
	Vector<uint8_t> body;

	bool has_header(const String &p_lower_name) const { return headers.has(p_lower_name); }
	String get_header(const String &p_lower_name) const;
	String get_body_string() const;
};

class HTTPServerLite {
public:
	static constexpr int MAX_BODY_SIZE = 8 * 1024 * 1024;
	static constexpr int MAX_HEADER_SIZE = 64 * 1024;
	static constexpr int MAX_CONNECTIONS = 16;

private:
	enum ConnectionState {
		STATE_READING, // Waiting for (the rest of) a request.
		STATE_HANDLING, // A request was handed out; the owner must answer it.
		STATE_STREAMING, // A chunked (or close-delimited) stream is open.
		STATE_CLOSING, // Flushing the last bytes, then closing.
	};

	struct Connection {
		int id = 0;
		Ref<StreamPeerTCP> peer;
		ConnectionState state = STATE_READING;
		Vector<uint8_t> in;
		Vector<uint8_t> out;
		int out_offset = 0;
		bool keep_alive = true;
		bool http10 = false;
		bool stream_chunked = true;
		bool sent_continue = false;
		uint64_t last_activity_usec = 0;
		uint64_t request_start_usec = 0; // First byte of the request being read; 0 when none is in progress.
	};

	Ref<TCPServer> server;
	HashMap<int, Connection> connections;
	int next_connection_id = 1;
	List<HTTPLiteRequest> requests;
	Vector<int> closed_connections;
	uint64_t idle_timeout_usec = 60 * 1000000ULL; // Keep-alive connection with no request in progress.
	uint64_t read_timeout_usec = 10 * 1000000ULL; // Whole request (headers and body), from its first byte.

	void _accept_connections();
	bool _evict_oldest_idle();
	bool _poll_connection(Connection &p_conn, uint64_t p_now);
	void _try_parse(Connection &p_conn);
	void _queue(Connection &p_conn, const uint8_t *p_data, int p_size);
	void _queue(Connection &p_conn, const String &p_text);
	bool _flush(Connection &p_conn);
	void _fail(Connection &p_conn, int p_status, const String &p_message);
	String _build_head(int p_status, const Vector<String> &p_headers) const;

public:
	static String get_status_text(int p_status);

	// Listens on 127.0.0.1. Port 0 picks a free port (see get_port()).
	Error listen(int p_port);
	void stop();
	bool is_listening() const;
	int get_port() const;
	// p_idle_usec: how long a connection may wait between requests. p_read_usec: how long a request may take to
	// arrive, measured from its first byte (trickling bytes does not extend it).
	void set_timeouts(uint64_t p_idle_usec, uint64_t p_read_usec);

	// Accepts connections, reads requests and writes pending output until p_budget_usec is spent.
	void poll(uint64_t p_budget_usec);

	bool has_request() const { return !requests.is_empty(); }
	HTTPLiteRequest pop_request();
	// Ids of connections that closed since the last call.
	Vector<int> take_closed_connections();
	bool is_connection_open(int p_connection_id) const;
	int get_connection_count() const { return connections.size(); }

	// Answers the request handed out on p_connection_id. p_headers are "Name: value" lines; Content-Length
	// and Connection are added. p_close closes the connection after the response.
	void send_response(int p_connection_id, int p_status, const Vector<String> &p_headers, const String &p_body, bool p_close = false);
	// Starts a long-lived response (chunked for HTTP/1.1). Write with stream_write(), finish with end_stream().
	Error begin_stream(int p_connection_id, int p_status, const Vector<String> &p_headers);
	Error stream_write(int p_connection_id, const String &p_data);
	void end_stream(int p_connection_id);
	bool is_streaming(int p_connection_id) const;

	~HTTPServerLite();
};
