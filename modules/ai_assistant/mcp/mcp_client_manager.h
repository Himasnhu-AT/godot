/**************************************************************************/
/*  mcp_client_manager.h                                                  */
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

// Owned by W4. Interface used by the plugin; keep these public methods.
// Loads mcp_servers.json ({"mcpServers": {"name": {"command", "args", "env"} | {"url", "headers"}}}),
// connects to each server and registers its tools as "mcp__<server>__<tool>" in AIToolRegistry.

#include "core/object/object.h"
#include "core/variant/array.h"

class MCPClientManager : public Object {
	GDCLASS(MCPClientManager, Object);

	static MCPClientManager *singleton;

public:
	static MCPClientManager *get_singleton() { return singleton; }

	// Empty setting: <ai_get_data_dir()>/mcp_servers.json.
	String get_config_path() const;
	Error reload();
	void stop_all();
	void poll();
	// [{ name, transport, state ("connecting"|"ready"|"error"|"stopped"), error, tool_count }]
	Array get_status() const;

	MCPClientManager();
	~MCPClientManager();
};
