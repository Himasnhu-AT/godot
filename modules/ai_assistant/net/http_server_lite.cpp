/**************************************************************************/
/*  http_server_lite.cpp                                                  */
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

#include "http_server_lite.h"

#include "core/os/os.h"

String HTTPLiteRequest::get_header(const String &p_lower_name) const {
	const String *v = headers.getptr(p_lower_name);
	return v ? *v : String();
}

String HTTPLiteRequest::get_body_string() const {
	String s;
	if (!body.is_empty()) {
		s.append_utf8((const char *)body.ptr(), body.size());
	}
	return s;
}

String HTTPServerLite::get_status_text(int p_status) {
	switch (p_status) {
		case 100:
			return "Continue";
		case 200:
			return "OK";
		case 202:
			return "Accepted";
		case 204:
			return "No Content";
		case 400:
			return "Bad Request";
		case 401:
			return "Unauthorized";
		case 403:
			return "Forbidden";
		case 404:
			return "Not Found";
		case 405:
			return "Method Not Allowed";
		case 406:
			return "Not Acceptable";
		case 408:
			return "Request Timeout";
		case 411:
			return "Length Required";
		case 413:
			return "Content Too Large";
		case 415:
			return "Unsupported Media Type";
		case 421:
			return "Misdirected Request";
		case 431:
			return "Request Header Fields Too Large";
		case 500:
			return "Internal Server Error";
		case 503:
			return "Service Unavailable";
		case 505:
			return "HTTP Version Not Supported";
		default:
			return "Unknown";
	}
}

Error HTTPServerLite::listen(int p_port) {
	ERR_FAIL_COND_V(p_port < 0 || p_port > 65535, ERR_INVALID_PARAMETER);
	stop();
	server.instantiate();
	const Error err = server->listen(p_port, IPAddress("127.0.0.1"));
	if (err != OK) {
		server.unref();
	}
	return err;
}

void HTTPServerLite::stop() {
	for (KeyValue<int, Connection> &E : connections) {
		E.value.peer->disconnect_from_host();
	}
	connections.clear();
	requests.clear();
	closed_connections.clear();
	if (server.is_valid()) {
		server->stop();
		server.unref();
	}
}

bool HTTPServerLite::is_listening() const {
	return server.is_valid() && server->is_listening();
}

int HTTPServerLite::get_port() const {
	return server.is_valid() ? server->get_local_port() : 0;
}

void HTTPServerLite::set_timeouts(uint64_t p_idle_usec, uint64_t p_read_usec) {
	idle_timeout_usec = p_idle_usec;
	read_timeout_usec = p_read_usec;
}

// Frees a slot by closing the connection that has waited longest without a request in progress.
bool HTTPServerLite::_evict_oldest_idle() {
	Connection *oldest = nullptr;
	for (KeyValue<int, Connection> &E : connections) {
		Connection &c = E.value;
		if (c.state != STATE_READING || !c.in.is_empty() || !c.out.is_empty()) {
			continue;
		}
		if (!oldest || c.last_activity_usec < oldest->last_activity_usec || (c.last_activity_usec == oldest->last_activity_usec && c.id < oldest->id)) {
			oldest = &c;
		}
	}
	if (!oldest) {
		return false;
	}
	const int id = oldest->id;
	oldest->peer->disconnect_from_host();
	connections.erase(id);
	closed_connections.push_back(id);
	return true;
}

void HTTPServerLite::_accept_connections() {
	while (server->is_connection_available()) {
		Ref<StreamPeerTCP> peer = server->take_connection();
		if (peer.is_null()) {
			break;
		}
		if (connections.size() >= MAX_CONNECTIONS && !_evict_oldest_idle()) {
			const CharString busy = String("HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").utf8();
			int sent = 0;
			peer->put_partial_data((const uint8_t *)busy.get_data(), busy.length(), sent);
			peer->disconnect_from_host();
			continue;
		}
		peer->set_no_delay(true);
		Connection c;
		c.id = next_connection_id++;
		c.peer = peer;
		c.last_activity_usec = OS::get_singleton()->get_ticks_usec();
		connections.insert(c.id, c);
	}
}

void HTTPServerLite::_queue(Connection &p_conn, const uint8_t *p_data, int p_size) {
	if (p_size <= 0) {
		return;
	}
	const int old = p_conn.out.size();
	p_conn.out.resize(old + p_size);
	memcpy(p_conn.out.ptrw() + old, p_data, p_size);
}

void HTTPServerLite::_queue(Connection &p_conn, const String &p_text) {
	const CharString utf8 = p_text.utf8();
	_queue(p_conn, (const uint8_t *)utf8.get_data(), utf8.length());
}

bool HTTPServerLite::_flush(Connection &p_conn) {
	while (p_conn.out_offset < p_conn.out.size()) {
		int sent = 0;
		const Error err = p_conn.peer->put_partial_data(p_conn.out.ptr() + p_conn.out_offset, p_conn.out.size() - p_conn.out_offset, sent);
		if (err != OK) {
			return false;
		}
		if (sent <= 0) {
			break; // Socket buffer full; try again next poll.
		}
		p_conn.out_offset += sent;
		p_conn.last_activity_usec = OS::get_singleton()->get_ticks_usec();
	}
	if (p_conn.out_offset >= p_conn.out.size()) {
		p_conn.out.clear();
		p_conn.out_offset = 0;
	}
	return true;
}

String HTTPServerLite::_build_head(int p_status, const Vector<String> &p_headers) const {
	String head = "HTTP/1.1 " + itos(p_status) + " " + get_status_text(p_status) + "\r\n";
	for (const String &h : p_headers) {
		head += h + "\r\n";
	}
	return head;
}

void HTTPServerLite::_fail(Connection &p_conn, int p_status, const String &p_message) {
	const CharString body = p_message.utf8();
	String head = _build_head(p_status, Vector<String>{ "Content-Type: text/plain; charset=utf-8" });
	head += "Content-Length: " + itos(body.length()) + "\r\nConnection: close\r\n\r\n";
	_queue(p_conn, head);
	_queue(p_conn, (const uint8_t *)body.get_data(), body.length());
	p_conn.in.clear();
	p_conn.state = STATE_CLOSING;
}

static int _find_header_end(const Vector<uint8_t> &p_buf) {
	const uint8_t *b = p_buf.ptr();
	for (int i = 3; i < p_buf.size(); i++) {
		if (b[i] == '\n' && b[i - 1] == '\r' && b[i - 2] == '\n' && b[i - 3] == '\r') {
			return i + 1;
		}
	}
	return -1;
}

void HTTPServerLite::_try_parse(Connection &p_conn) {
	if (p_conn.state != STATE_READING || p_conn.in.is_empty()) {
		return;
	}
	const int header_end = _find_header_end(p_conn.in);
	if (header_end < 0) {
		if (p_conn.in.size() > MAX_HEADER_SIZE) {
			_fail(p_conn, 431, "Request headers are too large.");
		}
		return;
	}
	if (header_end > MAX_HEADER_SIZE) {
		_fail(p_conn, 431, "Request headers are too large.");
		return;
	}

	String head;
	head.append_utf8((const char *)p_conn.in.ptr(), header_end - 4);
	const Vector<String> lines = head.split("\r\n");
	if (lines.is_empty()) {
		_fail(p_conn, 400, "Malformed request.");
		return;
	}
	const Vector<String> request_line = lines[0].split(" ", false);
	if (request_line.size() != 3) {
		_fail(p_conn, 400, "Malformed request line.");
		return;
	}

	HTTPLiteRequest req;
	req.connection_id = p_conn.id;
	req.method = request_line[0];
	req.target = request_line[1];
	req.version = request_line[2];
	if (!req.version.begins_with("HTTP/1.")) {
		_fail(p_conn, 505, "Only HTTP/1.x is supported.");
		return;
	}
	const int query = req.target.find_char('?');
	req.path = query >= 0 ? req.target.substr(0, query) : req.target;

	for (int i = 1; i < lines.size(); i++) {
		const String &line = lines[i];
		if (line.is_empty()) {
			continue;
		}
		const int colon = line.find_char(':');
		if (colon <= 0) {
			_fail(p_conn, 400, "Malformed header line.");
			return;
		}
		const String name = line.substr(0, colon).strip_edges().to_lower();
		const String value = line.substr(colon + 1).strip_edges();
		if (req.headers.has(name)) {
			req.headers[name] = req.headers[name] + ", " + value;
		} else {
			req.headers.insert(name, value);
		}
	}

	if (req.has_header("transfer-encoding")) {
		_fail(p_conn, 411, "Chunked request bodies are not supported; send Content-Length.");
		return;
	}
	int64_t content_length = 0;
	if (req.has_header("content-length")) {
		const String cl = req.get_header("content-length");
		if (cl.is_empty() || !cl.is_valid_int() || cl.begins_with("-") || cl.begins_with("+")) {
			_fail(p_conn, 400, "Invalid Content-Length.");
			return;
		}
		content_length = cl.to_int();
		if (content_length > MAX_BODY_SIZE) {
			_fail(p_conn, 413, "Request body is too large.");
			return;
		}
	}

	if (p_conn.in.size() - header_end < content_length) {
		if (!p_conn.sent_continue && req.get_header("expect").to_lower() == "100-continue") {
			p_conn.sent_continue = true;
			_queue(p_conn, String("HTTP/1.1 100 Continue\r\n\r\n"));
		}
		return; // Wait for the rest of the body.
	}

	req.body.resize(content_length);
	if (content_length > 0) {
		memcpy(req.body.ptrw(), p_conn.in.ptr() + header_end, content_length);
	}
	const int consumed = header_end + content_length;
	const int remaining = p_conn.in.size() - consumed;
	if (remaining > 0) {
		memmove(p_conn.in.ptrw(), p_conn.in.ptr() + consumed, remaining);
	}
	p_conn.in.resize(remaining);
	p_conn.sent_continue = false;
	p_conn.request_start_usec = 0;

	const String connection = req.get_header("connection").to_lower();
	p_conn.http10 = req.version == "HTTP/1.0";
	if (p_conn.http10) {
		p_conn.keep_alive = connection.contains("keep-alive");
	} else {
		p_conn.keep_alive = !connection.contains("close");
	}
	p_conn.state = STATE_HANDLING;
	requests.push_back(req);
}

bool HTTPServerLite::_poll_connection(Connection &p_conn, uint64_t p_now) {
	p_conn.peer->poll();
	const StreamPeerTCP::Status status = p_conn.peer->get_status();
	if (status != StreamPeerTCP::STATUS_CONNECTED) {
		return false;
	}

	// Read whatever arrived (bounded, so a client can't make us buffer without limit).
	const int64_t cap = (int64_t)MAX_HEADER_SIZE + MAX_BODY_SIZE + 1024;
	int available = p_conn.peer->get_available_bytes();
	while (available > 0 && p_conn.in.size() < cap && p_conn.state != STATE_CLOSING) {
		const int to_read = MIN(available, (int)MIN((int64_t)65536, cap - p_conn.in.size()));
		const int old = p_conn.in.size();
		p_conn.in.resize(old + to_read);
		int got = 0;
		const Error err = p_conn.peer->get_partial_data(p_conn.in.ptrw() + old, to_read, got);
		p_conn.in.resize(old + MAX(got, 0));
		if (err != OK) {
			return false;
		}
		if (got <= 0) {
			break;
		}
		p_conn.last_activity_usec = p_now;
		available = p_conn.peer->get_available_bytes();
	}

	_try_parse(p_conn);

	if (!_flush(p_conn)) {
		return false;
	}
	if (p_conn.state == STATE_CLOSING && p_conn.out.is_empty()) {
		return false;
	}

	if (p_conn.state == STATE_READING) {
		if (p_conn.in.is_empty()) {
			p_conn.request_start_usec = 0;
			if (p_now - p_conn.last_activity_usec > idle_timeout_usec) {
				return false;
			}
		} else {
			// The deadline runs from the first byte of the request, so trickling bytes can't hold the slot.
			if (p_conn.request_start_usec == 0) {
				p_conn.request_start_usec = p_now;
			}
			if (p_now - p_conn.request_start_usec > read_timeout_usec) {
				_fail(p_conn, 408, "Request timed out.");
				_flush(p_conn);
				return false;
			}
		}
	}
	return true;
}

void HTTPServerLite::poll(uint64_t p_budget_usec) {
	if (server.is_null()) {
		return;
	}
	const uint64_t start = OS::get_singleton()->get_ticks_usec();
	_accept_connections();

	Vector<int> to_close;
	for (KeyValue<int, Connection> &E : connections) {
		const uint64_t now = OS::get_singleton()->get_ticks_usec();
		if (!_poll_connection(E.value, now)) {
			to_close.push_back(E.key);
		}
		if (now - start > p_budget_usec) {
			break; // The remaining connections get their turn next poll.
		}
	}
	for (int id : to_close) {
		Connection *c = connections.getptr(id);
		if (c) {
			c->peer->disconnect_from_host();
			connections.erase(id);
			closed_connections.push_back(id);
		}
	}
}

HTTPLiteRequest HTTPServerLite::pop_request() {
	ERR_FAIL_COND_V(requests.is_empty(), HTTPLiteRequest());
	HTTPLiteRequest r = requests.front()->get();
	requests.pop_front();
	return r;
}

Vector<int> HTTPServerLite::take_closed_connections() {
	Vector<int> ret = closed_connections;
	closed_connections.clear();
	return ret;
}

bool HTTPServerLite::is_connection_open(int p_connection_id) const {
	return connections.has(p_connection_id);
}

bool HTTPServerLite::is_streaming(int p_connection_id) const {
	const Connection *c = connections.getptr(p_connection_id);
	return c && c->state == STATE_STREAMING;
}

void HTTPServerLite::send_response(int p_connection_id, int p_status, const Vector<String> &p_headers, const String &p_body, bool p_close) {
	Connection *c = connections.getptr(p_connection_id);
	if (!c) {
		return; // The client went away.
	}
	ERR_FAIL_COND_MSG(c->state != STATE_HANDLING, "HTTP response sent for a connection that has no pending request.");
	const bool close = p_close || !c->keep_alive;
	const CharString body = p_body.utf8();
	String head = _build_head(p_status, p_headers);
	head += "Content-Length: " + itos(body.length()) + "\r\n";
	head += close ? "Connection: close\r\n\r\n" : "Connection: keep-alive\r\n\r\n";
	_queue(*c, head);
	_queue(*c, (const uint8_t *)body.get_data(), body.length());
	c->state = close ? STATE_CLOSING : STATE_READING;
	c->last_activity_usec = OS::get_singleton()->get_ticks_usec();
	_flush(*c);
	if (c->state == STATE_READING) {
		_try_parse(*c); // A pipelined request may already be buffered.
	}
}

Error HTTPServerLite::begin_stream(int p_connection_id, int p_status, const Vector<String> &p_headers) {
	Connection *c = connections.getptr(p_connection_id);
	ERR_FAIL_NULL_V(c, ERR_DOES_NOT_EXIST);
	ERR_FAIL_COND_V_MSG(c->state != STATE_HANDLING, ERR_INVALID_PARAMETER, "HTTP stream started for a connection that has no pending request.");
	c->stream_chunked = !c->http10;
	String head = _build_head(p_status, p_headers);
	if (c->stream_chunked) {
		head += "Transfer-Encoding: chunked\r\n";
		head += c->keep_alive ? "Connection: keep-alive\r\n\r\n" : "Connection: close\r\n\r\n";
	} else {
		c->keep_alive = false;
		head += "Connection: close\r\n\r\n";
	}
	_queue(*c, head);
	c->state = STATE_STREAMING;
	_flush(*c);
	return OK;
}

Error HTTPServerLite::stream_write(int p_connection_id, const String &p_data) {
	Connection *c = connections.getptr(p_connection_id);
	if (!c || c->state != STATE_STREAMING) {
		return ERR_DOES_NOT_EXIST;
	}
	const CharString data = p_data.utf8();
	if (data.length() == 0) {
		return OK;
	}
	if (c->stream_chunked) {
		_queue(*c, String::num_int64(data.length(), 16) + "\r\n");
		_queue(*c, (const uint8_t *)data.get_data(), data.length());
		_queue(*c, String("\r\n"));
	} else {
		_queue(*c, (const uint8_t *)data.get_data(), data.length());
	}
	_flush(*c);
	return OK;
}

void HTTPServerLite::end_stream(int p_connection_id) {
	Connection *c = connections.getptr(p_connection_id);
	if (!c || c->state != STATE_STREAMING) {
		return;
	}
	if (c->stream_chunked) {
		_queue(*c, String("0\r\n\r\n"));
	}
	c->state = (c->stream_chunked && c->keep_alive) ? STATE_READING : STATE_CLOSING;
	c->last_activity_usec = OS::get_singleton()->get_ticks_usec();
	_flush(*c);
	if (c->state == STATE_READING) {
		_try_parse(*c);
	}
}

HTTPServerLite::~HTTPServerLite() {
	stop();
}
