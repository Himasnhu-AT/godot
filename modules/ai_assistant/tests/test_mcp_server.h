/**************************************************************************/
/*  test_mcp_server.h                                                     */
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

#include "../core/ai_instance_registry.h"
#include "../core/ai_tool_registry.h"
#include "../core/tools/ai_echo_tool.h"
#include "../mcp/mcp_protocol.h"
#include "../mcp/mcp_server.h"
#include "../mcp/mcp_stdio_bridge.h"
#include "../net/http_server_lite.h"
#include "support/mcp_test_client.h"

#include "core/io/file_access.h"
#include "core/io/json.h"
#include "tests/test_macros.h"

namespace TestMCPServer {

static const char *INIT_BODY = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-11-25\",\"capabilities\":{},\"clientInfo\":{\"name\":\"t\",\"version\":\"1\"}}}";

static Vector<String> auth_headers(MCPServer *p_server, const String &p_session = String()) {
	Vector<String> h;
	h.push_back("Authorization: Bearer " + p_server->get_token());
	h.push_back("Content-Type: application/json");
	h.push_back("Accept: application/json, text/event-stream");
	if (!p_session.is_empty()) {
		h.push_back("Mcp-Session-Id: " + p_session);
		h.push_back("MCP-Protocol-Version: 2025-11-25");
	}
	return h;
}

// Starts a server on a free port with its instance file in a temporary data dir.
struct ServerFixture {
	MCPTestDataDir data_dir;
	MCPServer *server = nullptr;
	Error start_error = FAILED;

	ServerFixture() {
		server = memnew(MCPServer);
		server->set_allowed_origins("https://allowed.example");
		start_error = server->start(0);
	}
	~ServerFixture() {
		server->stop();
		memdelete(server);
	}
};

TEST_CASE("[AI][MCPServer] Request without a bearer token is rejected with 401") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	Vector<String> headers;
	headers.push_back("Content-Type: application/json");

	// Act
	const MCPTestResponse r = client.request("POST", "/mcp", headers, INIT_BODY);

	// Assert
	REQUIRE(r.complete);
	CHECK(r.status == 401);
	CHECK(r.header("www-authenticate").begins_with("Bearer"));
}

TEST_CASE("[AI][MCPServer] Request with a wrong bearer token is rejected with 401") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	Vector<String> headers;
	const String token = f.server->get_token();
	const String wrong = token.substr(0, token.length() - 1) + (token.ends_with("0") ? "1" : "0");
	headers.push_back("Authorization: Bearer " + wrong);

	// Act
	const MCPTestResponse r = client.request("POST", "/mcp", headers, INIT_BODY);

	// Assert
	CHECK(r.status == 401);
}

TEST_CASE("[AI][MCPServer] Request from a foreign Origin is rejected with 403") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	Vector<String> headers = auth_headers(f.server);
	headers.push_back("Origin: https://evil.example");

	// Act
	const MCPTestResponse r = client.request("POST", "/mcp", headers, INIT_BODY);

	// Assert
	CHECK(r.status == 403);
}

TEST_CASE("[AI][MCPServer] Request with a rebinding Host header is rejected with 403") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	const String body = INIT_BODY;
	String raw = "POST /mcp HTTP/1.1\r\nHost: evil.example:" + itos(f.server->get_port()) + "\r\n";
	raw += "Authorization: Bearer " + f.server->get_token() + "\r\nContent-Length: " + itos(body.utf8().length()) + "\r\n\r\n" + body;

	// Act
	client.send_raw(raw);
	const MCPTestResponse r = client.read_response();

	// Assert
	CHECK(r.status == 403);
}

TEST_CASE("[AI][MCPServer] Origin check allows localhost and the allowlist only") {
	CHECK(MCPServer::is_origin_allowed("http://localhost:5173", ""));
	CHECK(MCPServer::is_origin_allowed("http://127.0.0.1", ""));
	CHECK(MCPServer::is_origin_allowed("https://[::1]:8080", ""));
	CHECK(MCPServer::is_origin_allowed("https://tool.example", "https://other.example, https://tool.example/"));
	CHECK_FALSE(MCPServer::is_origin_allowed("http://localhost.evil.example", ""));
	CHECK_FALSE(MCPServer::is_origin_allowed("http://127.0.0.1.nip.io:80", ""));
	CHECK_FALSE(MCPServer::is_origin_allowed("null", ""));
	CHECK_FALSE(MCPServer::is_origin_allowed("file://localhost", ""));
}

TEST_CASE("[AI][MCPServer] Token comparison matches only the exact token") {
	CHECK(MCPServer::constant_time_equals("abc123", "abc123"));
	CHECK_FALSE(MCPServer::constant_time_equals("abc123", "abc124"));
	CHECK_FALSE(MCPServer::constant_time_equals("abc123", "abc1234"));
	CHECK_FALSE(MCPServer::constant_time_equals("", ""));
}

TEST_CASE("[AI][MCPServer] Initialize from a local Origin returns a session id") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	Vector<String> headers = auth_headers(f.server);
	headers.push_back("Origin: http://localhost:6274");

	// Act
	const MCPTestResponse r = client.request("POST", "/mcp", headers, INIT_BODY);

	// Assert
	REQUIRE(r.complete);
	CHECK(r.status == 200);
	CHECK(r.header("mcp-session-id").length() == 32);
	CHECK(r.header("content-type").begins_with("application/json"));
	CHECK(r.header("access-control-allow-origin") == "http://localhost:6274");
	const Dictionary body = JSON::parse_string(r.body);
	CHECK(String(Dictionary(body["result"])["protocolVersion"]) == "2025-11-25");
}

TEST_CASE("[AI][MCPServer] Unknown session id is rejected with 404") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));

	// Act
	const MCPTestResponse r = client.request("POST", "/mcp", auth_headers(f.server, "deadbeef"), "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");

	// Assert
	CHECK(r.status == 404);
}

TEST_CASE("[AI][MCPServer] Keep-alive connection serves initialize, notification and tools/list") {
	// Arrange
	AIToolRegistry::get_singleton()->register_tool(memnew(AIEchoTool));
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));

	// Act
	const MCPTestResponse init = client.request("POST", "/mcp", auth_headers(f.server), INIT_BODY);
	const String session = init.header("mcp-session-id");
	const MCPTestResponse notified = client.request("POST", "/mcp", auth_headers(f.server, session), "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}");
	const MCPTestResponse list = client.request("POST", "/mcp", auth_headers(f.server, session), "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");

	// Assert
	CHECK(init.status == 200);
	CHECK(notified.status == 202);
	CHECK(notified.body.is_empty());
	REQUIRE(list.status == 200);
	CHECK(list.body.contains("\"name\":\"echo\""));
	CHECK(client.is_connected());

	AIToolRegistry::get_singleton()->unregister_tool("echo");
}

TEST_CASE("[AI][MCPServer] Tools call echo over plain JSON returns the echoed text") {
	// Arrange
	AIToolRegistry::get_singleton()->register_tool(memnew(AIEchoTool));
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	const String session = client.request("POST", "/mcp", auth_headers(f.server), INIT_BODY).header("mcp-session-id");
	Vector<String> headers = auth_headers(f.server, session);
	headers.erase("Accept: application/json, text/event-stream");
	headers.push_back("Accept: application/json");

	// Act
	const MCPTestResponse r = client.request("POST", "/mcp", headers, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"echo\",\"arguments\":{\"text\":\"over http\"}}}");

	// Assert
	REQUIRE(r.status == 200);
	CHECK(r.header("content-type").begins_with("application/json"));
	const Dictionary body = JSON::parse_string(r.body);
	CHECK(int(body["id"]) == 3);
	const Array content = Dictionary(body["result"])["content"];
	REQUIRE(content.size() >= 1);
	CHECK(String(Dictionary(content[0])["text"]) == "over http");

	AIToolRegistry::get_singleton()->unregister_tool("echo");
}

TEST_CASE("[AI][MCPServer] Tools call echo with SSE accepted streams the result event") {
	// Arrange
	AIToolRegistry::get_singleton()->register_tool(memnew(AIEchoTool));
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	const String session = client.request("POST", "/mcp", auth_headers(f.server), INIT_BODY).header("mcp-session-id");

	// Act
	const MCPTestResponse r = client.request("POST", "/mcp", auth_headers(f.server, session), "{\"jsonrpc\":\"2.0\",\"id\":\"call-1\",\"method\":\"tools/call\",\"params\":{\"name\":\"echo\",\"arguments\":{\"text\":\"streamed\"}}}");

	// Assert
	REQUIRE(r.status == 200);
	CHECK(r.header("content-type").begins_with("text/event-stream"));
	CHECK(r.body.begins_with("event: message\ndata: {"));
	CHECK(r.body.contains("\"id\":\"call-1\""));
	CHECK(r.body.contains("streamed"));

	AIToolRegistry::get_singleton()->unregister_tool("echo");
}

TEST_CASE("[AI][MCPServer] Chunked request body is rejected with 411") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	String raw = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + itos(f.server->get_port()) + "\r\n";
	raw += "Authorization: Bearer " + f.server->get_token() + "\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n";

	// Act
	client.send_raw(raw);
	const MCPTestResponse r = client.read_response();

	// Assert
	CHECK(r.status == 411);
}

TEST_CASE("[AI][MCPServer] Delete ends the session and later requests get 404") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	const String session = client.request("POST", "/mcp", auth_headers(f.server), INIT_BODY).header("mcp-session-id");

	// Act
	const MCPTestResponse del = client.request("DELETE", "/mcp", auth_headers(f.server, session));
	const MCPTestResponse after = client.request("POST", "/mcp", auth_headers(f.server, session), "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\"}");

	// Assert
	CHECK(del.status == 200);
	CHECK(after.status == 404);
}

TEST_CASE("[AI][MCPServer] Start registers an owner-only instance file and stop removes it") {
	// Arrange
	MCPTestDataDir data_dir;
	MCPServer *server = memnew(MCPServer);

	// Act
	const Error err = server->start(0);
	const String path = AIInstanceRegistry::get_instances_dir().path_join(itos(OS::get_singleton()->get_process_id()) + ".json");
	const bool existed = FileAccess::exists(path);
	const Vector<Dictionary> live = AIInstanceRegistry::list_live_instances();
	const BitField<FileAccess::UnixPermissionFlags> perms = FileAccess::get_unix_permissions(path);
	server->stop();
	const bool exists_after_stop = FileAccess::exists(path);
	memdelete(server);

	// Assert
	REQUIRE(err == OK);
	CHECK(existed);
	REQUIRE(live.size() == 1);
	CHECK(String(live[0]["url"]).begins_with("http://127.0.0.1:"));
	CHECK(int(live[0]["schemaVersion"]) == 1);
#ifdef UNIX_ENABLED
	CHECK((int64_t(perms) & 0077) == 0);
#endif
	CHECK_FALSE(exists_after_stop);
}

#ifdef UNIX_ENABLED
TEST_CASE("[AI][MCPServer] Saved access token file is readable by its owner only") {
	// Arrange
	ServerFixture f;
	const String path = f.data_dir.get_path().path_join("mcp_server_token");

	// Act
	f.server->rotate_token();
	const int64_t perms = int64_t(FileAccess::get_unix_permissions(path)) & 0777;
	const String saved = FileAccess::get_file_as_string(path).strip_edges();

	// Assert
	REQUIRE(f.start_error == OK);
	CHECK(perms == 0600);
	CHECK(saved == f.server->get_token());
}
#endif

TEST_CASE("[AI][MCPServer] Instance registry skips stale heartbeats") {
	// Arrange
	MCPTestDataDir data_dir;
	Dictionary stale;
	stale["schemaVersion"] = 1;
	stale["pid"] = OS::get_singleton()->get_process_id();
	stale["port"] = 1;
	stale["token"] = "x";
	stale["url"] = "http://127.0.0.1:1/mcp";
	stale["heartbeatUnix"] = (int64_t)OS::get_singleton()->get_unix_time() - 3600;
	{
		Ref<FileAccess> fa = FileAccess::open(AIInstanceRegistry::get_instances_dir().path_join("stale.json"), FileAccess::WRITE);
		fa->store_string(JSON::stringify(stale));
	}

	// Act
	const Vector<Dictionary> live = AIInstanceRegistry::list_live_instances();

	// Assert
	CHECK(live.is_empty());
}

TEST_CASE("[AI][MCPServer] Connection info carries the URL, token and client commands") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);

	// Act
	const Dictionary info = f.server->get_connection_info();

	// Assert
	CHECK(String(info["url"]) == f.server->get_url());
	CHECK(String(info["token"]) == f.server->get_token());
	CHECK(String(info["token"]).length() == 64);
	CHECK(String(info["stdio_command"]).contains("--mcp-stdio --path"));
	CHECK(String(info["claude_code_command"]).contains("Authorization: Bearer " + f.server->get_token()));
}

TEST_CASE("[AI][MCPServer] Connection info is reachable through call() for the editor UI") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);

	// Act
	const bool has = f.server->has_method("get_connection_info");
	const Dictionary info = f.server->call("get_connection_info");
	const String url = f.server->call("get_url");

	// Assert
	CHECK(has);
	CHECK(String(info["url"]) == f.server->get_url());
	CHECK(url == f.server->get_url());
	CHECK(bool(f.server->call("is_running")));
}

TEST_CASE("[AI][MCPServer] Rotating the token rejects the old one") {
	// Arrange
	ServerFixture f;
	REQUIRE(f.start_error == OK);
	const String old_token = f.server->get_token();
	MCPTestClient client;
	REQUIRE(client.connect_to(f.server));
	Vector<String> headers;
	headers.push_back("Authorization: Bearer " + old_token);

	// Act
	f.server->rotate_token();
	const MCPTestResponse r = client.request("POST", "/mcp", headers, INIT_BODY);

	// Assert
	CHECK(f.server->get_token() != old_token);
	CHECK(r.status == 401);
}

TEST_CASE("[AI][MCPServer] Token is reused after a restart so saved client configs keep working") {
	// Arrange
	MCPTestDataDir data_dir;
	MCPServer *server = memnew(MCPServer);
	REQUIRE(server->start(0) == OK);
	const String first_token = server->get_token();
	server->stop();

	// Act
	REQUIRE(server->start(0) == OK);
	const String second_token = server->get_token();
	server->rotate_token();
	const String rotated = server->get_token();
	server->stop();
	REQUIRE(server->start(0) == OK);
	const String after_rotation_restart = server->get_token();
	server->stop();
	memdelete(server);

	// Assert
	CHECK(first_token.length() == 64);
	CHECK(second_token == first_token);
	CHECK(rotated != first_token);
	CHECK(after_rotation_restart == rotated);
}

// Writes a live instance entry (this process's pid, fresh heartbeat) for p_project_path.
static void write_instance_entry(const String &p_file, const String &p_project_path, int p_port) {
	Dictionary entry;
	entry["schemaVersion"] = 1;
	entry["pid"] = OS::get_singleton()->get_process_id();
	entry["port"] = p_port;
	entry["token"] = "test-token";
	entry["url"] = vformat("http://127.0.0.1:%d/mcp", p_port);
	entry["projectPath"] = p_project_path;
	entry["projectName"] = "A";
	entry["startedUnix"] = (int64_t)OS::get_singleton()->get_unix_time();
	entry["heartbeatUnix"] = (int64_t)OS::get_singleton()->get_unix_time();
	Ref<FileAccess> fa = FileAccess::open(AIInstanceRegistry::get_instances_dir().path_join(p_file), FileAccess::WRITE);
	fa->store_string(JSON::stringify(entry));
}

TEST_CASE("[AI][MCPStdioBridge] Project with no editor open finds no target and the error names the project") {
	// Arrange
	MCPTestDataDir data_dir;
	write_instance_entry("a.json", "/tmp/godot_ai_project_a", 6571);
	MCPStdioBridge::Target target;
	String error;

	// Act
	const Dictionary best = AIInstanceRegistry::find_best_instance("/tmp/godot_ai_project_b");
	const bool found = MCPStdioBridge::find_editor_target("/tmp/godot_ai_project_b", target, error);

	// Assert
	CHECK(best.is_empty());
	CHECK_FALSE(found);
	CHECK(error.contains("/tmp/godot_ai_project_b"));
}

TEST_CASE("[AI][MCPStdioBridge] Matching project or no project path finds the editor") {
	// Arrange
	MCPTestDataDir data_dir;
	write_instance_entry("a.json", "/tmp/godot_ai_project_a", 6571);
	MCPStdioBridge::Target by_path;
	MCPStdioBridge::Target any;
	String error;

	// Act
	const bool found_by_path = MCPStdioBridge::find_editor_target("/tmp/godot_ai_project_a/", by_path, error);
	const bool found_any = MCPStdioBridge::find_editor_target(String(), any, error);

	// Assert
	CHECK(found_by_path);
	CHECK(by_path.port == 6571);
	CHECK(found_any);
	CHECK(any.port == 6571);
}

// Connects a raw TCP client to p_server, polling the server until it has accepted the connection.
static Ref<StreamPeerTCP> connect_raw(HTTPServerLite &p_server) {
	Ref<StreamPeerTCP> peer;
	peer.instantiate();
	const int before = p_server.get_connection_count();
	peer->connect_to_host(IPAddress("127.0.0.1"), p_server.get_port());
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + 3000;
	while (OS::get_singleton()->get_ticks_msec() < deadline) {
		peer->poll();
		p_server.poll(10000);
		if (peer->get_status() == StreamPeerTCP::STATUS_CONNECTED && p_server.get_connection_count() > before) {
			break;
		}
		OS::get_singleton()->delay_usec(1000);
	}
	return peer;
}

TEST_CASE("[AI][HTTPServerLite] Connection trickling a request is closed at the read deadline") {
	// Arrange
	HTTPServerLite server;
	REQUIRE(server.listen(0) == OK);
	server.set_timeouts(60 * 1000000ULL, 300000); // Whole request within 300 ms.
	Ref<StreamPeerTCP> peer = connect_raw(server);
	REQUIRE(peer->get_status() == StreamPeerTCP::STATUS_CONNECTED);
	const CharString request = String("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Slow: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa").utf8();

	// Act: one byte every 10 ms for up to 1.5 s, never finishing the headers.
	bool closed = false;
	uint64_t closed_after_ms = 0;
	const uint64_t start = OS::get_singleton()->get_ticks_msec();
	for (int i = 0; i < request.length() && !closed; i++) {
		int sent = 0;
		peer->put_partial_data((const uint8_t *)request.get_data() + i, 1, sent);
		OS::get_singleton()->delay_usec(10000);
		server.poll(10000);
		closed = server.get_connection_count() == 0;
		closed_after_ms = OS::get_singleton()->get_ticks_msec() - start;
	}

	// Assert
	CHECK(closed);
	CHECK(closed_after_ms < 1000);
	CHECK(server.take_closed_connections().size() == 1);
}

TEST_CASE("[AI][HTTPServerLite] With every slot taken a new request evicts the oldest idle connection") {
	// Arrange
	HTTPServerLite server;
	REQUIRE(server.listen(0) == OK);
	Vector<Ref<StreamPeerTCP>> idle;
	for (int i = 0; i < HTTPServerLite::MAX_CONNECTIONS; i++) {
		idle.push_back(connect_raw(server));
	}
	REQUIRE(server.get_connection_count() == HTTPServerLite::MAX_CONNECTIONS);
	Ref<StreamPeerTCP> peer;
	peer.instantiate();
	peer->connect_to_host(IPAddress("127.0.0.1"), server.get_port());
	const CharString request = String("GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n").utf8();

	// Act
	bool sent_request = false;
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + 3000;
	while (!server.has_request() && OS::get_singleton()->get_ticks_msec() < deadline) {
		peer->poll();
		if (!sent_request && peer->get_status() == StreamPeerTCP::STATUS_CONNECTED) {
			int sent = 0;
			peer->put_partial_data((const uint8_t *)request.get_data(), request.length(), sent);
			sent_request = true;
		}
		server.poll(10000);
		OS::get_singleton()->delay_usec(1000);
	}
	const Vector<int> closed = server.take_closed_connections();

	// Assert
	CHECK(server.has_request());
	CHECK(server.get_connection_count() == HTTPServerLite::MAX_CONNECTIONS);
	CHECK(closed.size() == 1);
	CHECK((closed.size() == 1 && closed[0] == 1)); // The first, oldest connection.
}

TEST_CASE("[AI][MCPStdioBridge] URL parsing accepts http URLs only") {
	String host;
	int port = 0;
	String path;
	CHECK(MCPStdioBridge::parse_url("http://127.0.0.1:6570/mcp", host, port, path));
	CHECK(host == "127.0.0.1");
	CHECK(port == 6570);
	CHECK(path == "/mcp");
	CHECK(MCPStdioBridge::parse_url("http://localhost/mcp", host, port, path));
	CHECK(port == 80);
	CHECK_FALSE(MCPStdioBridge::parse_url("https://127.0.0.1:6570/mcp", host, port, path));
	CHECK_FALSE(MCPStdioBridge::parse_url("http://user@127.0.0.1:6570/mcp", host, port, path));
}

} // namespace TestMCPServer
