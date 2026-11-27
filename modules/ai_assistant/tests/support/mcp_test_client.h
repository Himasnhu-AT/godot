/**************************************************************************/
/*  mcp_test_client.h                                                     */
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

// Test helpers (W3): a raw HTTP/1.1 client over StreamPeerTCP that polls an in-process MCPServer (and the
// AIOpsExecutor) while it waits, and a temporary data directory for the instance registry.

#include "../../core/ai_ops_executor.h"
#include "../../core/ai_settings.h"
#include "../../mcp/mcp_server.h"

#include "core/io/dir_access.h"
#include "core/io/stream_peer_tcp.h"
#include "core/os/os.h"
#include "core/templates/hash_map.h"

// Points ai_get_data_dir() at a fresh temporary directory for the lifetime of the object.
class MCPTestDataDir {
	String path;

public:
	MCPTestDataDir() {
		path = OS::get_singleton()->get_temp_path().path_join("godot_ai_mcp_test_" + itos(OS::get_singleton()->get_process_id()) + "_" + itos(OS::get_singleton()->get_ticks_usec()));
		DirAccess::make_dir_recursive_absolute(path);
		ai_set_data_dir_override(path);
	}
	String get_path() const { return path; }
	~MCPTestDataDir() {
		ai_set_data_dir_override(String());
		Ref<DirAccess> da = DirAccess::open(path);
		if (da.is_valid()) {
			da->erase_contents_recursive();
		}
		DirAccess::remove_absolute(path);
	}
};

struct MCPTestResponse {
	bool complete = false;
	int status = 0;
	HashMap<String, String> headers; // Lower-case names.
	String body; // De-chunked.

	String header(const String &p_lower_name) const {
		const String *v = headers.getptr(p_lower_name);
		return v ? *v : String();
	}
};

class MCPTestClient {
	Ref<StreamPeerTCP> peer;
	Vector<uint8_t> in;
	MCPServer *server = nullptr;

	static int _find(const Vector<uint8_t> &p_buf, int p_from, const char *p_needle) {
		const int nl = (int)strlen(p_needle);
		for (int i = p_from; i + nl <= p_buf.size(); i++) {
			if (memcmp(p_buf.ptr() + i, p_needle, nl) == 0) {
				return i;
			}
		}
		return -1;
	}

	// Parses one full response from the front of "in". Returns the bytes consumed, or 0 when incomplete.
	int _try_parse(MCPTestResponse &r_response, bool p_closed) {
		const int head_end = _find(in, 0, "\r\n\r\n");
		if (head_end < 0) {
			return 0;
		}
		String head;
		head.append_utf8((const char *)in.ptr(), head_end);
		const Vector<String> lines = head.split("\r\n");
		MCPTestResponse r;
		r.status = lines[0].get_slicec(' ', 1).to_int();
		for (int i = 1; i < lines.size(); i++) {
			const int colon = lines[i].find_char(':');
			if (colon > 0) {
				r.headers[lines[i].substr(0, colon).strip_edges().to_lower()] = lines[i].substr(colon + 1).strip_edges();
			}
		}
		int pos = head_end + 4;
		Vector<uint8_t> body;
		if (r.header("transfer-encoding").to_lower() == "chunked") {
			while (true) {
				const int line_end = _find(in, pos, "\r\n");
				if (line_end < 0) {
					return 0;
				}
				String size_str;
				size_str.append_utf8((const char *)in.ptr() + pos, line_end - pos);
				const int size = size_str.strip_edges().hex_to_int();
				pos = line_end + 2;
				if (size == 0) {
					if (in.size() < pos + 2) {
						return 0;
					}
					pos += 2;
					break;
				}
				if (in.size() < pos + size + 2) {
					return 0;
				}
				const int old = body.size();
				body.resize(old + size);
				memcpy(body.ptrw() + old, in.ptr() + pos, size);
				pos += size + 2;
			}
		} else if (r.headers.has("content-length")) {
			const int len = r.header("content-length").to_int();
			if (in.size() < pos + len) {
				return 0;
			}
			body.resize(len);
			if (len > 0) {
				memcpy(body.ptrw(), in.ptr() + pos, len);
			}
			pos += len;
		} else {
			if (!p_closed) {
				return 0;
			}
			body.resize(in.size() - pos);
			if (body.size() > 0) {
				memcpy(body.ptrw(), in.ptr() + pos, body.size());
			}
			pos = in.size();
		}
		if (!body.is_empty()) {
			r.body.append_utf8((const char *)body.ptr(), body.size());
		}
		r.complete = true;
		r_response = r;
		return pos;
	}

public:
	void pump() {
		if (server) {
			server->poll(2000);
		}
		if (AIOpsExecutor::get_singleton()) {
			AIOpsExecutor::get_singleton()->poll(2000);
		}
		if (peer.is_valid()) {
			peer->poll();
			const int avail = peer->get_available_bytes();
			if (avail > 0) {
				const int old = in.size();
				in.resize(old + avail);
				int got = 0;
				peer->get_partial_data(in.ptrw() + old, avail, got);
				in.resize(old + got);
			}
		}
	}

	bool connect_to(MCPServer *p_server) {
		server = p_server;
		peer.instantiate();
		if (peer->connect_to_host(IPAddress("127.0.0.1"), p_server->get_port()) != OK) {
			return false;
		}
		const uint64_t start = OS::get_singleton()->get_ticks_usec();
		while (OS::get_singleton()->get_ticks_usec() - start < 3000000) {
			pump();
			if (peer->get_status() == StreamPeerTCP::STATUS_CONNECTED) {
				return true;
			}
			OS::get_singleton()->delay_usec(500);
		}
		return false;
	}

	bool is_connected() {
		peer->poll();
		return peer->get_status() == StreamPeerTCP::STATUS_CONNECTED;
	}

	void send_raw(const String &p_text) {
		const CharString utf8 = p_text.utf8();
		peer->put_data((const uint8_t *)utf8.get_data(), utf8.length());
	}

	// Sends a request with Host and Content-Length added. p_headers are full "Name: value" lines.
	void send(const String &p_method, const String &p_path, const Vector<String> &p_headers, const String &p_body = String()) {
		String req = p_method + " " + p_path + " HTTP/1.1\r\n";
		req += "Host: 127.0.0.1:" + itos(server->get_port()) + "\r\n";
		for (const String &h : p_headers) {
			req += h + "\r\n";
		}
		req += "Content-Length: " + itos(p_body.utf8().length()) + "\r\n\r\n";
		req += p_body;
		send_raw(req);
	}

	MCPTestResponse read_response(uint64_t p_timeout_usec = 5000000) {
		MCPTestResponse r;
		const uint64_t start = OS::get_singleton()->get_ticks_usec();
		while (OS::get_singleton()->get_ticks_usec() - start < p_timeout_usec) {
			pump();
			const bool closed = peer->get_status() != StreamPeerTCP::STATUS_CONNECTED;
			const int consumed = _try_parse(r, closed);
			if (consumed > 0) {
				const int remaining = in.size() - consumed;
				if (remaining > 0) {
					memmove(in.ptrw(), in.ptr() + consumed, remaining);
				}
				in.resize(remaining);
				return r;
			}
			if (closed) {
				break;
			}
			OS::get_singleton()->delay_usec(500);
		}
		return r;
	}

	MCPTestResponse request(const String &p_method, const String &p_path, const Vector<String> &p_headers, const String &p_body = String()) {
		send(p_method, p_path, p_headers, p_body);
		return read_response();
	}

	~MCPTestClient() {
		if (peer.is_valid()) {
			peer->disconnect_from_host();
		}
	}
};
