/**************************************************************************/
/*  mcp_client.h                                                          */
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

// Owned by W4. JSON-RPC 2.0 client for one external MCP server (stdio or Streamable HTTP).
// Main thread only: connect, poll and call from the editor's main loop. Transports may use worker threads
// internally and hand data back through mutex-protected queues.

#include "../net/ai_http_stream.h"
#include "../net/sse_parser.h"

#include "core/io/file_access.h"
#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/templates/hash_map.h"
#include "core/templates/list.h"
#include "core/templates/local_vector.h"
#include "core/templates/safe_refcount.h"
#include "core/variant/callable.h"
#include "core/variant/dictionary.h"

// Moves JSON-RPC messages between the client and one server. Called on the main thread only.
class MCPTransport {
public:
	// Starts the transport (spawns the process, ...). On failure get_error() explains why.
	virtual Error open() = 0;
	// Stops the transport and releases its resources. Safe to call more than once.
	virtual void close() = 0;
	// Queues one JSON-RPC message (request, notification or response).
	virtual void send(const Dictionary &p_message) = 0;
	// Appends every message received since the last call: a Dictionary, or an Array for a JSON-RPC batch.
	virtual void poll(LocalVector<Variant> &r_messages) = 0;
	// False once the transport can no longer deliver messages (process exited, session expired, ...).
	virtual bool is_alive() const = 0;
	virtual String get_error() const = 0;
	virtual String get_kind() const = 0; // "stdio", "http", or a test name.
	// Called once the protocol version is negotiated (the HTTP transport sends it as a header).
	virtual void set_protocol_version(const String &p_version) {}
	// Diagnostic text (stderr of a stdio server). Never contains configured secrets.
	virtual String get_log() const { return String(); }
	virtual ~MCPTransport() {}
};

struct MCPStdioProcess;

// Spawns the server with OS::execute_with_pipe() and exchanges newline-delimited JSON on stdin/stdout.
// On Unix the server runs through /usr/bin/env, which sets its environment: the configured "env" variables and a
// wider PATH, without the editor's provider API keys (unless "env" lists them). The editor's own environment is
// never modified. close() does not wait: the I/O thread closes stdin, then stops the process in the background.
class MCPStdioTransport : public MCPTransport {
public:
	static constexpr int MAX_LOG_CHARS = 16384;
	static constexpr int MAX_LINE_BYTES = 64 * 1024 * 1024;
	// After close(): how long the server may take to exit on stdin EOF, then on SIGTERM, before SIGKILL.
	static constexpr uint64_t EXIT_GRACE_USEC = 300000;
	static constexpr uint64_t TERM_GRACE_USEC = 300000;

private:
	String command;
	Vector<String> args;
	Dictionary env;

	String error;
	String resolved_path;
	ProcessID pid = 0;
	bool alive = false;
	int exit_code = 0;
	uint64_t next_exit_check_usec = 0;
	MCPStdioProcess *process = nullptr; // Pipes, I/O thread and queues; handed to the shutdown list by close().
	String final_log; // The log once the process is released.

	Error _spawn(Dictionary &r_info);

public:
	virtual Error open() override;
	virtual void close() override;
	virtual void send(const Dictionary &p_message) override;
	virtual void poll(LocalVector<Variant> &r_messages) override;
	virtual bool is_alive() const override { return alive; }
	virtual String get_error() const override { return error; }
	virtual String get_kind() const override { return "stdio"; }
	virtual String get_log() const override;

	// Provider API key variables of the editor that servers only get when their "env" config sets them.
	static Vector<String> get_provider_key_vars();
	// Waits until every closed server process has stopped (bounded by the grace periods). Main thread; editor exit.
	static void finish_shutdowns();

	String get_resolved_path() const { return resolved_path; }
	ProcessID get_pid() const { return pid; }

	MCPStdioTransport(const String &p_command, const Vector<String> &p_args, const Dictionary &p_env);
	virtual ~MCPStdioTransport() override;
};

// MCP Streamable HTTP: every message is POSTed; the answer is JSON or an SSE stream.
class MCPHttpTransport : public MCPTransport {
	struct Request {
		Ref<AIHttpStream> stream;
		Variant id; // Request id, NIL for notifications and responses.
		bool is_notification = false;
		int status = 0;
		bool sse = false;
		bool answered = false;
		SSEParser parser;
		LocalVector<uint8_t> body;
	};

	String url;
	Vector<String> extra_headers; // "Name: value"
	String session_id;
	String protocol_version;
	String error;
	bool alive = false;
	bool threaded = true;
	int request_timeout_ms = 600000;
	List<Request *> requests;
	List<Dictionary> queued; // Held back while a notification POST is in flight, to keep messages ordered.

	void _start(const Dictionary &p_message);
	void _deliver(Request *p_request, const String &p_text, LocalVector<Variant> &r_messages);
	void _finish(Request *p_request, const String &p_error, LocalVector<Variant> &r_messages);
	bool _notification_in_flight() const;

public:
	virtual Error open() override;
	virtual void close() override;
	virtual void send(const Dictionary &p_message) override;
	virtual void poll(LocalVector<Variant> &r_messages) override;
	virtual bool is_alive() const override { return alive; }
	virtual String get_error() const override { return error; }
	virtual String get_kind() const override { return "http"; }
	virtual void set_protocol_version(const String &p_version) override { protocol_version = p_version; }

	// Tests: drive the HTTP requests from poll() instead of worker threads.
	void set_threaded(bool p_threaded) { threaded = p_threaded; }
	String get_session_id() const { return session_id; }

	MCPHttpTransport(const String &p_url, const Dictionary &p_headers);
	virtual ~MCPHttpTransport() override;
};

class MCPClient : public RefCounted {
	GDCLASS(MCPClient, RefCounted);

public:
	enum State {
		STATE_DISCONNECTED,
		STATE_CONNECTING, // initialize, notifications/initialized, tools/list.
		STATE_READY,
		STATE_ERROR,
	};

	static constexpr int DEFAULT_TIMEOUT_MS = 30000;
	static constexpr int TOOL_CALL_TIMEOUT_MS = 60000;
	static constexpr int MAX_TOOL_PAGES = 100;
	static constexpr const char *CLIENT_NAME = "godot-editor-ai";

private:
	enum RequestKind {
		REQUEST_INITIALIZE,
		REQUEST_TOOLS_LIST,
		REQUEST_TOOL_CALL,
		REQUEST_GENERIC,
	};

	struct PendingRequest {
		RequestKind kind = REQUEST_GENERIC;
		String method;
		uint64_t deadline_usec = 0;
		Callable done;
	};

	String server_name;
	MCPTransport *transport = nullptr;
	String transport_kind;
	State state = STATE_DISCONNECTED;
	String error;
	String saved_log;

	int64_t next_id = 1;
	HashMap<int64_t, PendingRequest> pending;

	Array tools;
	Array tools_accum;
	uint64_t tools_version = 0;
	int tools_pages = 0;
	bool tools_listing = false;
	bool tools_refresh_queued = false;

	String protocol_version;
	Dictionary server_info;
	Dictionary server_capabilities;
	String instructions;
	uint64_t ready_since_usec = 0;

	int default_timeout_ms = DEFAULT_TIMEOUT_MS;
	int tool_timeout_ms = TOOL_CALL_TIMEOUT_MS;

	int64_t _send_request(RequestKind p_kind, const String &p_method, const Dictionary &p_params, int p_timeout_ms, const Callable &p_done = Callable());
	void _send(const Dictionary &p_message);
	void _handle_message(const Variant &p_message);
	void _handle_server_request(const Dictionary &p_message);
	void _handle_notification(const Dictionary &p_message);
	void _handle_response(const Dictionary &p_message);
	void _complete(int64_t p_id, const PendingRequest &p_request, const Dictionary &p_response);
	void _request_tools(const String &p_cursor);
	void _refresh_tools();
	void _tools_list_ended();
	void _fail(const String &p_error);
	void _close_transport();
	void _fail_pending(const String &p_error);

	static bool _id_to_int(const Variant &p_id, int64_t &r_id);
	static Dictionary _error_response(const String &p_message, int p_code = -32603);

public:
	void set_server_name(const String &p_name) { server_name = p_name; }
	String get_server_name() const { return server_name; }

	// Takes ownership of p_transport (deleted on disconnect). Call before connect_to_server().
	void set_transport(MCPTransport *p_transport);
	// Opens the transport and sends initialize. Progress happens in poll().
	Error connect_to_server();
	// Closes the transport. Every pending tool call completes with an error.
	void disconnect_from_server();
	void poll();

	State get_state() const { return state; }
	static String state_to_string(State p_state);
	String get_error() const { return error; }
	String get_log() const;
	String get_transport_kind() const { return transport_kind; }
	Array get_tools() const { return tools; }
	// Increments every time a complete tools/list arrives.
	uint64_t get_tools_version() const { return tools_version; }
	String get_protocol_version() const { return protocol_version; }
	Dictionary get_server_info() const { return server_info; }
	String get_instructions() const { return instructions; }
	uint64_t get_ready_since_usec() const { return ready_since_usec; }
	int get_pending_count() const { return pending.size(); }

	// p_done is called exactly once, on the main thread, with AIToolResult::to_dict().
	void call_tool(const String &p_name, const Dictionary &p_arguments, const Callable &p_done, int p_timeout_ms = -1);
	// Any request. p_done is called exactly once with the JSON-RPC response ({"result": ...} or {"error": {...}}).
	void request(const String &p_method, const Dictionary &p_params, const Callable &p_done, int p_timeout_ms = -1);
	void set_timeouts(int p_default_ms, int p_tool_call_ms);

	// Absolute path of an executable: p_command itself when it has a path, else the first match in PATH and in
	// common install locations (a GUI-launched editor has a minimal PATH). Empty when nothing matches.
	static String resolve_command(const String &p_command);
	static Vector<String> get_command_search_dirs();
	// Integral floats (JSON parsing turns 3 into 3.0) become ints, recursively, so servers see integers.
	static Variant normalize_numbers(const Variant &p_value);

	MCPClient();
	~MCPClient();
};
