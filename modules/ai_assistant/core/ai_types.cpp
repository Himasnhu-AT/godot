/**************************************************************************/
/*  ai_types.cpp                                                          */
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

#include "ai_types.h"

const char *ai_risk_to_string(AIRisk p_risk) {
	switch (p_risk) {
		case AIRisk::READ:
			return "read";
		case AIRisk::EDIT_UNDOABLE:
			return "edit_undoable";
		case AIRisk::WRITE_FS:
			return "write_fs";
		case AIRisk::EXECUTE:
			return "execute";
		case AIRisk::DESTRUCTIVE:
			return "destructive";
		case AIRisk::RUNTIME:
			return "runtime";
	}
	return "unknown";
}

static const char *_block_type_names[] = { "text", "image", "tool_use", "tool_result", "thinking" };

Dictionary AIContentBlock::to_dict() const {
	Dictionary d;
	d["type"] = _block_type_names[type];
	switch (type) {
		case TEXT:
		case THINKING:
			d["text"] = text;
			break;
		case IMAGE:
			d["media_type"] = media_type;
			d["data"] = data;
			break;
		case TOOL_USE:
			d["id"] = id;
			d["name"] = name;
			d["input"] = input;
			break;
		case TOOL_RESULT:
			d["id"] = id;
			d["name"] = name; // The tool_use name; Gemini's functionResponse needs it.
			d["text"] = text;
			d["is_error"] = is_error;
			if (!images.is_empty()) {
				d["images"] = images;
			}
			break;
	}
	if (!opaque.is_empty()) {
		d["opaque"] = opaque;
	}
	return d;
}

AIContentBlock AIContentBlock::from_dict(const Dictionary &p_dict) {
	AIContentBlock b;
	const String t = p_dict.get("type", "text");
	for (int i = 0; i < 5; i++) {
		if (t == _block_type_names[i]) {
			b.type = (Type)i;
		}
	}
	b.text = p_dict.get("text", String());
	b.id = p_dict.get("id", String());
	b.name = p_dict.get("name", String());
	b.input = p_dict.get("input", Dictionary());
	b.is_error = p_dict.get("is_error", false);
	b.media_type = p_dict.get("media_type", String());
	b.data = p_dict.get("data", String());
	b.images = p_dict.get("images", Array());
	b.opaque = p_dict.get("opaque", Dictionary());
	return b;
}

AIContentBlock AIContentBlock::make_text(const String &p_text) {
	AIContentBlock b;
	b.type = TEXT;
	b.text = p_text;
	return b;
}

AIContentBlock AIContentBlock::make_tool_use(const String &p_id, const String &p_name, const Dictionary &p_input) {
	AIContentBlock b;
	b.type = TOOL_USE;
	b.id = p_id;
	b.name = p_name;
	b.input = p_input;
	return b;
}

String AIMessage::get_text() const {
	String s;
	for (const AIContentBlock &b : content) {
		if (b.type == AIContentBlock::TEXT) {
			s += b.text;
		}
	}
	return s;
}

Dictionary AIMessage::to_dict() const {
	Dictionary d;
	d["role"] = role == ROLE_USER ? "user" : "assistant";
	Array arr;
	for (const AIContentBlock &b : content) {
		arr.push_back(b.to_dict());
	}
	d["content"] = arr;
	return d;
}

AIMessage AIMessage::from_dict(const Dictionary &p_dict) {
	AIMessage m;
	m.role = String(p_dict.get("role", "user")) == "assistant" ? ROLE_ASSISTANT : ROLE_USER;
	const Array arr = p_dict.get("content", Array());
	for (int i = 0; i < arr.size(); i++) {
		m.content.push_back(AIContentBlock::from_dict(arr[i]));
	}
	return m;
}

AIMessage AIMessage::make_user_text(const String &p_text) {
	AIMessage m;
	m.role = ROLE_USER;
	m.content.push_back(AIContentBlock::make_text(p_text));
	return m;
}

AIToolResult AIToolResult::ok(const String &p_text, const Dictionary &p_structured) {
	AIToolResult r;
	r.text = p_text;
	r.structured = p_structured;
	return r;
}

AIToolResult AIToolResult::error(const String &p_text) {
	AIToolResult r;
	r.is_error = true;
	r.text = p_text;
	return r;
}

Dictionary AIToolResult::to_dict() const {
	Dictionary d;
	d["is_error"] = is_error;
	d["text"] = text;
	d["images"] = images;
	d["structured"] = structured;
	return d;
}

AIToolResult AIToolResult::from_dict(const Dictionary &p_dict) {
	AIToolResult r;
	r.is_error = p_dict.get("is_error", false);
	r.text = p_dict.get("text", String());
	r.images = p_dict.get("images", Array());
	r.structured = p_dict.get("structured", Dictionary());
	return r;
}

Dictionary AIToolResult::to_mcp() const {
	Array content;
	if (!text.is_empty() || images.is_empty()) {
		Dictionary t;
		t["type"] = "text";
		t["text"] = text;
		content.push_back(t);
	}
	for (int i = 0; i < images.size(); i++) {
		const Dictionary img = images[i];
		Dictionary c;
		c["type"] = "image";
		c["mimeType"] = img.get("media_type", "image/png");
		c["data"] = img.get("data", String());
		content.push_back(c);
	}
	Dictionary d;
	d["content"] = content;
	d["isError"] = is_error;
	if (!structured.is_empty()) {
		d["structuredContent"] = structured;
	}
	return d;
}

AIToolResult AIToolResult::from_mcp(const Dictionary &p_result) {
	AIToolResult r;
	r.is_error = p_result.get("isError", false);
	r.structured = p_result.get("structuredContent", Dictionary());
	const Array content = p_result.get("content", Array());
	for (int i = 0; i < content.size(); i++) {
		const Dictionary c = content[i];
		const String type = c.get("type", "");
		if (type == "text") {
			if (!r.text.is_empty()) {
				r.text += "\n";
			}
			r.text += String(c.get("text", ""));
		} else if (type == "image") {
			Dictionary img;
			img["media_type"] = c.get("mimeType", "image/png");
			img["data"] = c.get("data", "");
			r.images.push_back(img);
		}
	}
	return r;
}
