/**************************************************************************/
/*  sse_parser.h                                                          */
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
// Incremental Server-Sent Events parser (https://html.spec.whatwg.org/multipage/server-sent-events.html).
// Feed raw bytes in any split; complete events become available as they end with a blank line.

#include "core/string/ustring.h"
#include "core/templates/list.h"
#include "core/templates/vector.h"

struct SSEEvent {
	String event; // "message" when the stream gave no "event:" field.
	String data; // "data:" lines joined with "\n".
	String id;
};

class SSEParser {
	Vector<uint8_t> line_buffer;
	bool last_was_cr = false;
	String cur_event;
	String cur_data;
	bool has_data = false;
	String last_id;
	List<SSEEvent> events;

	void _process_line(const String &p_line);
	void _dispatch();

public:
	void feed(const uint8_t *p_data, int p_size);
	void feed(const Vector<uint8_t> &p_data) { feed(p_data.ptr(), p_data.size()); }
	// Call at end of stream: dispatches a final event that had no trailing blank line.
	void finish();
	bool has_event() const { return !events.is_empty(); }
	SSEEvent pop_event();
	void reset();
};
