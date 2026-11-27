/**************************************************************************/
/*  mcp_types.h                                                           */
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

// FROZEN CONTRACT (milestone 1). Shared by the MCP server (W3) and client (W4).

#include "core/string/ustring.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

// Newest first. The server answers initialize with the client's version when supported, else the first one.
inline constexpr const char *MCP_PROTOCOL_VERSIONS[] = { "2025-11-25", "2025-06-18", "2025-03-26" };
inline constexpr const char *MCP_LATEST_PROTOCOL_VERSION = "2025-11-25";

#define MCP_SERVER_NAME "godot-editor"
#define MCP_ENDPOINT_PATH "/mcp"
#define MCP_HEADER_SESSION_ID "Mcp-Session-Id"
#define MCP_HEADER_PROTOCOL_VERSION "MCP-Protocol-Version"

// Remote tools from an external MCP server are registered as "mcp__<server>__<tool>".
#define MCP_REMOTE_TOOL_PREFIX "mcp__"

enum MCPErrorCode {
	MCP_PARSE_ERROR = -32700,
	MCP_INVALID_REQUEST = -32600,
	MCP_METHOD_NOT_FOUND = -32601,
	MCP_INVALID_PARAMS = -32602,
	MCP_INTERNAL_ERROR = -32603,
	MCP_REQUEST_CANCELLED = -32800,
};

namespace MCPJsonRpc {

inline Dictionary make_request(const Variant &p_id, const String &p_method, const Dictionary &p_params = Dictionary()) {
	Dictionary d;
	d["jsonrpc"] = "2.0";
	d["id"] = p_id;
	d["method"] = p_method;
	if (!p_params.is_empty()) {
		d["params"] = p_params;
	}
	return d;
}

inline Dictionary make_notification(const String &p_method, const Dictionary &p_params = Dictionary()) {
	Dictionary d;
	d["jsonrpc"] = "2.0";
	d["method"] = p_method;
	if (!p_params.is_empty()) {
		d["params"] = p_params;
	}
	return d;
}

inline Dictionary make_result(const Variant &p_id, const Variant &p_result) {
	Dictionary d;
	d["jsonrpc"] = "2.0";
	d["id"] = p_id;
	d["result"] = p_result;
	return d;
}

inline Dictionary make_error(const Variant &p_id, int p_code, const String &p_message, const Variant &p_data = Variant()) {
	Dictionary err;
	err["code"] = p_code;
	err["message"] = p_message;
	if (p_data.get_type() != Variant::NIL) {
		err["data"] = p_data;
	}
	Dictionary d;
	d["jsonrpc"] = "2.0";
	d["id"] = p_id;
	d["error"] = err;
	return d;
}

} // namespace MCPJsonRpc
