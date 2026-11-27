/**************************************************************************/
/*  mcp_stdio_bridge.h                                                    */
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

// Owned by W3. Run with "godot --mcp-stdio --path <project>" (headless and quiet; main.cpp creates this main loop):
// reads newline-delimited JSON-RPC from stdin and forwards each message to a running editor's MCP server over HTTP,
// writing every JSON-RPC message it gets back as one line on stdout.
//
// Target: GODOT_MCP_URL + GODOT_MCP_TOKEN when set, else the live editor instance whose project matches --path (an
// error when no editor has that project open). Only outside a project (no project.godot) does it use the most
// recently started live instance (see AIInstanceRegistry).

#include "core/os/main_loop.h"
#include "core/os/mutex.h"
#include "core/os/thread.h"
#include "core/templates/list.h"
#include "core/templates/safe_refcount.h"

struct MCPBridgeInput;

class MCPStdioBridge : public MainLoop {
	GDCLASS(MCPStdioBridge, MainLoop);

public:
	struct Target {
		String host;
		int port = 0;
		String path;
		String token;
		String description; // For stderr messages; never contains the token.
	};

	struct PostResult {
		Error error = OK; // Not OK: no HTTP response (connection failed, timeout...).
		int status = 0;
		String session_id; // Mcp-Session-Id response header.
		Vector<String> messages; // JSON-RPC messages from the body (JSON or SSE), one per entry.
		String body; // Raw body for error reporting (JSON responses only).
	};

	static constexpr int MAX_WORKERS = 8;

private:
	struct Worker {
		Thread thread;
		String line;
		MCPStdioBridge *bridge = nullptr;
		SafeFlag done;
	};

	bool quit = false;
	// Lines read from stdin. Shared with the reader thread, which frees it if it outlives the bridge.
	MCPBridgeInput *input = nullptr;
	Thread *reader_thread = nullptr;
	SafeFlag exiting;

	List<Worker *> workers; // Main thread only.

	Mutex state_mutex; // Guards target, session and initialize replay data.
	Target target;
	bool has_target = false;
	String session_id;
	String protocol_version;
	String initialize_line;
	uint64_t generation = 0; // Bumped when the session is replaced.

	Mutex reconnect_mutex; // Serializes rediscovery and re-initialization.
	Mutex out_mutex;

	static void _reader_func(void *p_userdata);
	static void _worker_func(void *p_userdata);

	void _handle_line(const String &p_line);
	bool _discover_target(Target &r_target, String &r_error);
	bool _reconnect(uint64_t p_seen_generation, bool p_rediscover, bool p_reinitialize);
	PostResult _post(const Target &p_target, const String &p_body, const String &p_session, const String &p_version);
	void _write_line(const String &p_line);
	void _write_error(const Variant &p_id, int p_code, const String &p_message);

public:
	// "http://host:port/path" (http only). Returns false when the URL can't be used.
	static bool parse_url(const String &p_url, String &r_host, int &r_port, String &r_path);
	static String get_no_editor_message();
	static String get_no_editor_for_project_message(const String &p_project_path);
	// The editor instance (see AIInstanceRegistry) for p_project_path; any live instance when the path is empty.
	static bool find_editor_target(const String &p_project_path, Target &r_target, String &r_error);

	virtual void initialize() override;
	virtual bool process(double p_time) override;
	virtual void finalize() override;
};
