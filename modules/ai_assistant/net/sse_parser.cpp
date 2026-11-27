/**************************************************************************/
/*  sse_parser.cpp                                                        */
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

#include "sse_parser.h"

void SSEParser::feed(const uint8_t *p_data, int p_size) {
	for (int i = 0; i < p_size; i++) {
		const uint8_t c = p_data[i];
		if (c == '\n' && last_was_cr) {
			last_was_cr = false; // CRLF: the CR already ended the line.
			continue;
		}
		last_was_cr = false;
		if (c == '\r' || c == '\n') {
			last_was_cr = c == '\r';
			String line;
			line.append_utf8((const char *)line_buffer.ptr(), line_buffer.size());
			line_buffer.clear();
			_process_line(line);
		} else {
			line_buffer.push_back(c);
		}
	}
}

void SSEParser::_process_line(const String &p_line) {
	if (p_line.is_empty()) {
		_dispatch();
		return;
	}
	if (p_line[0] == ':') {
		return; // Comment / keep-alive.
	}
	String field = p_line;
	String value;
	const int colon = p_line.find_char(':');
	if (colon != -1) {
		field = p_line.substr(0, colon);
		value = p_line.substr(colon + 1);
		if (value.begins_with(" ")) {
			value = value.substr(1);
		}
	}
	if (field == "event") {
		cur_event = value;
	} else if (field == "data") {
		if (has_data) {
			cur_data += "\n";
		}
		cur_data += value;
		has_data = true;
	} else if (field == "id") {
		if (value.find_char(0) == -1) {
			last_id = value;
		}
	}
	// "retry" and unknown fields are ignored.
}

void SSEParser::_dispatch() {
	if (has_data) {
		SSEEvent ev;
		ev.event = cur_event.is_empty() ? String("message") : cur_event;
		ev.data = cur_data;
		ev.id = last_id;
		events.push_back(ev);
	}
	cur_event = String();
	cur_data = String();
	has_data = false;
}

void SSEParser::finish() {
	if (!line_buffer.is_empty()) {
		String line;
		line.append_utf8((const char *)line_buffer.ptr(), line_buffer.size());
		line_buffer.clear();
		_process_line(line);
	}
	_dispatch();
}

SSEEvent SSEParser::pop_event() {
	ERR_FAIL_COND_V(events.is_empty(), SSEEvent());
	SSEEvent ev = events.front()->get();
	events.pop_front();
	return ev;
}

void SSEParser::reset() {
	line_buffer.clear();
	last_was_cr = false;
	cur_event = String();
	cur_data = String();
	has_data = false;
	last_id = String();
	events.clear();
}
