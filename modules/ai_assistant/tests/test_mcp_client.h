/**************************************************************************/
/*  test_mcp_client.h                                                     */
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

#include "../core/ai_settings.h"
#include "../core/ai_tool_registry.h"
#include "../mcp/mcp_client.h"
#include "../mcp/mcp_client_manager.h"
#include "../mcp/mcp_remote_tool.h"
#include "../mcp/mcp_types.h"
#include "support/fake_http_server.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

namespace TestMCPClient {

// Everything the client sent and everything the test wants it to receive. Owned by the test so it stays
// readable after the client deletes its transport.
struct FakeWire {
	Vector<Dictionary> sent;
	LocalVector<Variant> inbox;
	bool alive = true;
	bool opened = false;
	bool closed = false;
	String error;
	String protocol_version;

	void push(const String &p_json) { inbox.push_back(JSON::parse_string(p_json)); }
	Dictionary last_sent() const { return sent.is_empty() ? Dictionary() : sent[sent.size() - 1]; }
};

class FakeMCPTransport : public MCPTransport {
	FakeWire *wire = nullptr;

public:
	virtual Error open() override {
		wire->opened = true;
		return OK;
	}
	virtual void close() override { wire->closed = true; }
	virtual void send(const Dictionary &p_message) override { wire->sent.push_back(p_message); }
	virtual void poll(LocalVector<Variant> &r_messages) override {
		for (const Variant &v : wire->inbox) {
			r_messages.push_back(v);
		}
		wire->inbox.clear();
	}
	virtual bool is_alive() const override { return wire->alive; }
	virtual String get_error() const override { return wire->error; }
	virtual String get_kind() const override { return "fake"; }
	virtual void set_protocol_version(const String &p_version) override { wire->protocol_version = p_version; }

	explicit FakeMCPTransport(FakeWire *p_wire) { wire = p_wire; }
};

class ResultCollector : public Object {
public:
	int calls = 0;
	Dictionary last;
	Vector<Dictionary> all;
	void on_done(const Dictionary &p_result) {
		calls++;
		last = p_result;
		all.push_back(p_result);
	}
	void on_signal() { calls++; }
};

static const char *INIT_RESULT = "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2025-11-25\",\"capabilities\":{\"tools\":{\"listChanged\":true}},\"serverInfo\":{\"name\":\"fake\",\"version\":\"1\"}}}";

// Connects a client over a fake wire and answers initialize and a one-page tools/list (ids 1 and 2).
static Ref<MCPClient> make_ready_client(FakeWire &r_wire) {
	Ref<MCPClient> client;
	client.instantiate();
	client->set_server_name("fake");
	client->set_transport(memnew(FakeMCPTransport(&r_wire)));
	client->connect_to_server();
	r_wire.push(INIT_RESULT);
	client->poll();
	r_wire.push("{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":[{\"name\":\"echo\",\"inputSchema\":{\"type\":\"object\"}}]}}");
	client->poll();
	return client;
}

template <typename Predicate>
static bool poll_until(MCPClient *p_client, Predicate p_done, uint64_t p_timeout_ms = 10000) {
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + p_timeout_ms;
	while (!p_done()) {
		if (OS::get_singleton()->get_ticks_msec() > deadline) {
			return false;
		}
		p_client->poll();
		OS::get_singleton()->delay_usec(2000);
	}
	return true;
}

static String fixture_server_path() {
	const String path = TestUtils::get_executable_dir().path_join("../modules/ai_assistant/tests/support/fake_mcp_stdio_server.py").simplify_path();
	return FileAccess::exists(path) ? path : String();
}

static Dictionary status_of(MCPClientManager *p_manager, const String &p_name) {
	const Array status = p_manager->get_status();
	for (int i = 0; i < status.size(); i++) {
		const Dictionary d = status[i];
		if (String(d["name"]) == p_name) {
			return d;
		}
	}
	return Dictionary();
}

// ---------------------------------------------------------------------------------------------------------
// JSON-RPC client over an in-memory transport.

TEST_CASE("[AI][MCPClient] Connect sends initialize then lists every tools page and becomes ready") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client;
	client.instantiate();
	client->set_transport(memnew(FakeMCPTransport(&wire)));

	// Act
	const Error err = client->connect_to_server();
	const Dictionary init = wire.last_sent();
	wire.push("{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"fake\"}}}");
	client->poll();
	const int sent_after_init = wire.sent.size();
	wire.push("{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":[{\"name\":\"a\"},{\"name\":\"b\"}],\"nextCursor\":\"c2\"}}");
	client->poll();
	const MCPClient::State state_between_pages = client->get_state();
	const Dictionary second_list = wire.last_sent();
	wire.push("{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{\"tools\":[{\"name\":\"c\"}]}}");
	client->poll();

	// Assert
	CHECK(err == OK);
	CHECK(String(init["method"]) == "initialize");
	const Dictionary params = init["params"];
	CHECK(String(params["protocolVersion"]) == MCP_LATEST_PROTOCOL_VERSION);
	CHECK(Dictionary(params["capabilities"]).is_empty());
	CHECK(String(Dictionary(params["clientInfo"])["name"]) == "godot-editor-ai");
	REQUIRE(sent_after_init == 3);
	CHECK(String(wire.sent[1]["method"]) == "notifications/initialized");
	CHECK_FALSE(wire.sent[1].has("id"));
	CHECK(String(wire.sent[2]["method"]) == "tools/list");
	CHECK(state_between_pages == MCPClient::STATE_CONNECTING);
	CHECK(String(Dictionary(second_list["params"])["cursor"]) == "c2");
	CHECK(client->get_state() == MCPClient::STATE_READY);
	CHECK(client->get_tools().size() == 3);
	CHECK(client->get_tools_version() == 1);
	CHECK(client->get_protocol_version() == "2025-06-18");
	CHECK(wire.protocol_version == "2025-06-18");
}

TEST_CASE("[AI][MCPClient] Responses arriving out of order complete the matching tool calls") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);
	REQUIRE(client->get_state() == MCPClient::STATE_READY);
	ResultCollector first;
	ResultCollector second;
	Dictionary args;
	args["text"] = "x";
	client->call_tool("echo", args, callable_mp(&first, &ResultCollector::on_done));
	client->call_tool("echo", args, callable_mp(&second, &ResultCollector::on_done));
	const int64_t first_id = wire.sent[wire.sent.size() - 2]["id"];
	const int64_t second_id = wire.sent[wire.sent.size() - 1]["id"];

	// Act
	wire.push(vformat("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"second\"}]}}", second_id));
	wire.push(vformat("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"first\"}],\"isError\":true}}", first_id));
	wire.push(vformat("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"content\":[]}}", first_id)); // Duplicate: ignored.
	client->poll();

	// Assert
	CHECK(first_id != second_id);
	CHECK(first.calls == 1);
	CHECK(second.calls == 1);
	CHECK(String(first.last["text"]) == "first");
	CHECK(bool(first.last["is_error"]));
	CHECK(String(second.last["text"]) == "second");
	CHECK_FALSE(bool(second.last["is_error"]));
	CHECK(client->get_pending_count() == 0);
}

TEST_CASE("[AI][MCPClient] JSON-RPC error response completes the tool call with an error result") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);
	ResultCollector collector;
	client->call_tool("echo", Dictionary(), callable_mp(&collector, &ResultCollector::on_done));
	const int64_t id = wire.last_sent()["id"];

	// Act
	wire.push(vformat("{\"jsonrpc\":\"2.0\",\"id\":%d,\"error\":{\"code\":-32602,\"message\":\"bad args\"}}", id));
	client->poll();

	// Assert
	CHECK(collector.calls == 1);
	CHECK(bool(collector.last["is_error"]));
	CHECK(String(collector.last["text"]).contains("bad args"));
	CHECK(String(collector.last["text"]).contains("-32602"));
}

TEST_CASE("[AI][MCPClient] Server ping gets an empty result and unknown server requests get method not found") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);

	// Act
	wire.push("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"ping\"}");
	client->poll();
	const Dictionary pong = wire.last_sent();
	wire.push("{\"jsonrpc\":\"2.0\",\"id\":\"abc\",\"method\":\"sampling/createMessage\",\"params\":{}}");
	client->poll();
	const Dictionary refusal = wire.last_sent();

	// Assert
	CHECK(pong["id"].get_type() == Variant::INT);
	CHECK(int64_t(pong["id"]) == 7);
	CHECK(pong.has("result"));
	CHECK(Dictionary(pong["result"]).is_empty());
	CHECK(String(refusal["id"]) == "abc");
	CHECK(int(Dictionary(refusal["error"])["code"]) == MCP_METHOD_NOT_FOUND);
}

TEST_CASE("[AI][MCPClient] Tools list_changed notification refreshes the tools") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);
	const uint64_t version_before = client->get_tools_version();

	// Act
	wire.push("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/tools/list_changed\"}");
	client->poll();
	const Dictionary list_request = wire.last_sent();
	wire.push(vformat("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"tools\":[{\"name\":\"x\"},{\"name\":\"y\"}]}}", int64_t(list_request["id"])));
	client->poll();

	// Assert
	CHECK(String(list_request["method"]) == "tools/list");
	CHECK(client->get_tools_version() == version_before + 1);
	CHECK(client->get_tools().size() == 2);
	CHECK(client->get_state() == MCPClient::STATE_READY);
}

TEST_CASE("[AI][MCPClient] Refresh queued during a failed tools/list runs after the failure") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);
	wire.push("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/tools/list_changed\"}");
	client->poll();
	const Dictionary first_list = wire.last_sent();
	wire.push("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/tools/list_changed\"}"); // Arrives while listing.
	client->poll();
	const int sent_before = wire.sent.size();

	// Act
	wire.push(vformat("{\"jsonrpc\":\"2.0\",\"id\":%d,\"error\":{\"code\":-32603,\"message\":\"busy\"}}", int64_t(first_list["id"])));
	client->poll();

	// Assert
	CHECK(String(first_list["method"]) == "tools/list");
	REQUIRE(wire.sent.size() == sent_before + 1);
	const Dictionary retry = wire.last_sent();
	CHECK(String(retry["method"]) == "tools/list");
	CHECK(int64_t(retry["id"]) != int64_t(first_list["id"]));
	CHECK(client->get_state() == MCPClient::STATE_READY);
}

TEST_CASE("[AI][MCPClient] Refresh queued during a timed-out tools/list runs after the timeout") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);
	client->set_timeouts(1, 60000);
	wire.push("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/tools/list_changed\"}");
	client->poll();
	const Dictionary first_list = wire.last_sent();
	wire.push("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/tools/list_changed\"}");
	client->poll();
	const int sent_before = wire.sent.size();

	// Act
	OS::get_singleton()->delay_usec(5000);
	client->poll();

	// Assert
	CHECK(String(first_list["method"]) == "tools/list");
	REQUIRE(wire.sent.size() == sent_before + 1);
	CHECK(String(wire.last_sent()["method"]) == "tools/list");
	CHECK(client->get_state() == MCPClient::STATE_READY);
}

TEST_CASE("[AI][MCPClient] Tool call past its timeout completes with an error and sends a cancellation") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);
	client->set_timeouts(30000, 1);
	ResultCollector collector;
	client->call_tool("echo", Dictionary(), callable_mp(&collector, &ResultCollector::on_done));
	const int64_t id = wire.last_sent()["id"];

	// Act
	OS::get_singleton()->delay_usec(5000);
	client->poll();
	wire.push(vformat("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"content\":[]}}", id)); // Too late: ignored.
	client->poll();

	// Assert
	CHECK(collector.calls == 1);
	CHECK(bool(collector.last["is_error"]));
	CHECK(String(collector.last["text"]).contains("timed out"));
	const Dictionary cancel = wire.last_sent();
	CHECK(String(cancel["method"]) == "notifications/cancelled");
	CHECK(int64_t(Dictionary(cancel["params"])["requestId"]) == id);
	CHECK(client->get_state() == MCPClient::STATE_READY);
}

TEST_CASE("[AI][MCPClient] Lost transport fails pending tool calls and enters the error state") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);
	ResultCollector collector;
	client->call_tool("echo", Dictionary(), callable_mp(&collector, &ResultCollector::on_done));

	// Act
	wire.alive = false;
	wire.error = "process exited";
	client->poll();

	// Assert
	CHECK(client->get_state() == MCPClient::STATE_ERROR);
	CHECK(client->get_error() == "process exited");
	CHECK(collector.calls == 1);
	CHECK(bool(collector.last["is_error"]));
	CHECK(wire.closed);
}

TEST_CASE("[AI][MCPClient] Disconnect completes pending tool calls with an error exactly once") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);
	ResultCollector collector;
	client->call_tool("echo", Dictionary(), callable_mp(&collector, &ResultCollector::on_done));

	// Act
	client->disconnect_from_server();
	client->disconnect_from_server();

	// Assert
	CHECK(collector.calls == 1);
	CHECK(bool(collector.last["is_error"]));
	CHECK(client->get_state() == MCPClient::STATE_DISCONNECTED);
	CHECK(wire.closed);
}

TEST_CASE("[AI][MCPClient] Unsupported protocol version from the server ends in the error state") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client;
	client.instantiate();
	client->set_transport(memnew(FakeMCPTransport(&wire)));
	client->connect_to_server();

	// Act
	wire.push("{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2023-01-01\",\"capabilities\":{}}}");
	client->poll();

	// Assert
	CHECK(client->get_state() == MCPClient::STATE_ERROR);
	CHECK(client->get_error().contains("2023-01-01"));
	CHECK(wire.sent.size() == 1); // No notifications/initialized.
}

TEST_CASE("[AI][MCPClient] Tool call before the client is ready completes immediately with an error") {
	// Arrange
	Ref<MCPClient> client;
	client.instantiate();
	client->set_server_name("idle");
	ResultCollector collector;

	// Act
	client->call_tool("echo", Dictionary(), callable_mp(&collector, &ResultCollector::on_done));

	// Assert
	CHECK(collector.calls == 1);
	CHECK(bool(collector.last["is_error"]));
	CHECK(String(collector.last["text"]).contains("idle"));
}

TEST_CASE("[AI][MCPClient] Integral float arguments are sent as integers") {
	// Arrange
	FakeWire wire;
	Ref<MCPClient> client = make_ready_client(wire);
	Dictionary args;
	args["count"] = 3.0;
	args["ratio"] = 0.5;
	Array list;
	list.push_back(2.0);
	args["list"] = list;

	// Act
	client->call_tool("echo", args, Callable());
	const Dictionary sent_args = Dictionary(wire.last_sent()["params"])["arguments"];

	// Assert
	CHECK(sent_args["count"].get_type() == Variant::INT);
	CHECK(sent_args["ratio"].get_type() == Variant::FLOAT);
	CHECK(Array(sent_args["list"])[0].get_type() == Variant::INT);
}

// ---------------------------------------------------------------------------------------------------------
// Remote tool naming and risk.

TEST_CASE("[AI][MCPRemoteTool] Tool names are sanitized, capped at 64 characters and deduplicated") {
	// Arrange
	HashSet<String> used;
	const String long_name = String("x").repeat(100);

	// Act
	const String dotted = MCPRemoteTool::make_tool_name("github", "repo.create issue", used);
	const String collision = MCPRemoteTool::make_tool_name("github", "repo_create_issue", used);
	const String long_a = MCPRemoteTool::make_tool_name("github", long_name, used);
	const String long_b = MCPRemoteTool::make_tool_name("github", long_name + "y", used);
	const String empty = MCPRemoteTool::make_tool_name("github", "", used);

	// Assert
	CHECK(dotted == "mcp__github__repo_create_issue");
	CHECK(collision == "mcp__github__repo_create_issue_2");
	CHECK(long_a.length() == 64);
	CHECK(long_b.length() == 64);
	CHECK(long_a != long_b);
	CHECK(long_b.ends_with("_2"));
	CHECK(empty == "mcp__github__tool");
	for (const String &name : used) {
		CHECK(AIToolRegistry::is_valid_tool_name(name));
	}
}

TEST_CASE("[AI][MCPRemoteTool] Server keys are unique and never make one server's prefix match another's tools") {
	// Arrange
	HashSet<String> used;

	// Act
	const String plain = MCPRemoteTool::make_server_key("a", used);
	const String doubled = MCPRemoteTool::make_server_key("a__b", used);
	const String trailing = MCPRemoteTool::make_server_key("a_", used);
	const String spaced = MCPRemoteTool::make_server_key("My Server!", used);
	const String symbols = MCPRemoteTool::make_server_key("@@@", used);
	const String long_key = MCPRemoteTool::make_server_key(String("k").repeat(50), used);

	// Assert
	CHECK(plain == "a");
	CHECK(doubled == "a_b");
	CHECK(trailing == "a-2");
	CHECK(spaced == "My_Server");
	CHECK(symbols == "server");
	CHECK(long_key.length() == MCPRemoteTool::MAX_SERVER_KEY_LENGTH);
	const String prefix_a = String(MCP_REMOTE_TOOL_PREFIX) + plain + "__";
	CHECK_FALSE(MCPRemoteTool::make_tool_name(doubled, "t", used).begins_with(prefix_a));
	CHECK_FALSE(MCPRemoteTool::make_tool_name(trailing, "t", used).begins_with(prefix_a));
}

TEST_CASE("[AI][MCPRemoteTool] Remote tools are EXECUTE unless read-only hints are trusted") {
	// Arrange
	Dictionary annotations;
	annotations["readOnlyHint"] = true;
	Dictionary hinted;
	hinted["name"] = "read";
	hinted["annotations"] = annotations;
	Dictionary plain;
	plain["name"] = "plain";

	// Act
	const AIRisk untrusted = MCPRemoteTool::risk_from_annotations(hinted, false);
	const AIRisk trusted = MCPRemoteTool::risk_from_annotations(hinted, true);
	const AIRisk trusted_plain = MCPRemoteTool::risk_from_annotations(plain, true);

	// Assert
	CHECK(untrusted == AIRisk::EXECUTE);
	CHECK(trusted == AIRisk::READ);
	CHECK(trusted_plain == AIRisk::EXECUTE);
}

TEST_CASE("[AI][MCPRemoteTool] Setup prefixes the description with the server name and keeps the schema") {
	// Arrange
	Ref<MCPRemoteTool> tool;
	tool.instantiate();
	Dictionary schema;
	schema["type"] = "object";
	Dictionary properties;
	properties["q"] = AITool::make_property("string", "Query.");
	schema["properties"] = properties;
	Dictionary spec;
	spec["name"] = "search";
	spec["description"] = "Searches.";
	spec["inputSchema"] = schema;

	// Act
	tool->setup(Ref<MCPClient>(), "mcp__docs__search", "docs", spec, false);

	// Assert
	CHECK(tool->get_name() == "mcp__docs__search");
	CHECK(tool->get_remote_name() == "search");
	CHECK(tool->get_description() == "[docs] Searches.");
	CHECK(Dictionary(tool->get_input_schema()["properties"]).has("q"));
	CHECK(tool->is_async());
	CHECK(tool->get_risk() == AIRisk::EXECUTE);
}

// ---------------------------------------------------------------------------------------------------------
// Config.

TEST_CASE("[AI][MCPConfig] Claude-style config parses stdio and http servers with variable expansion") {
	// Arrange
	OS::get_singleton()->set_environment("GODOT_AI_MCP_TEST_TOKEN", "t0k");
	const String json = "{\"mcpServers\": {"
						"\"files\": {\"command\": \"npx\", \"args\": [\"-y\", \"pkg@${GODOT_AI_MCP_TEST_TOKEN}\"], \"env\": {\"KEY\": \"${GODOT_AI_MCP_TEST_TOKEN}\", \"OTHER\": \"${GODOT_AI_MCP_TEST_MISSING:-fallback}\"}},"
						"\"remote\": {\"type\": \"http\", \"url\": \"https://example.com/mcp\", \"headers\": {\"Authorization\": \"Bearer ${GODOT_AI_MCP_TEST_TOKEN}\"}},"
						"\"off\": {\"command\": \"x\", \"disabled\": true}"
						"}}";
	Vector<MCPClientManager::ServerConfig> servers;
	String error;

	// Act
	const Error err = MCPClientManager::parse_config(json, servers, error);
	OS::get_singleton()->unset_environment("GODOT_AI_MCP_TEST_TOKEN");

	// Assert
	REQUIRE(err == OK);
	REQUIRE(servers.size() == 3);
	CHECK(servers[0].name == "files");
	CHECK(servers[0].transport == "stdio");
	CHECK(servers[0].command == "npx");
	REQUIRE(servers[0].args.size() == 2);
	CHECK(servers[0].args[1] == "pkg@t0k");
	CHECK(String(servers[0].env["KEY"]) == "t0k");
	CHECK(String(servers[0].env["OTHER"]) == "fallback");
	CHECK(servers[0].error.is_empty());
	CHECK(servers[1].transport == "http");
	CHECK(servers[1].url == "https://example.com/mcp");
	CHECK(String(servers[1].headers["Authorization"]) == "Bearer t0k");
	CHECK(servers[2].disabled);
}

TEST_CASE("[AI][MCPConfig] Variable expansion handles missing, default and unterminated references") {
	// Arrange
	OS::get_singleton()->set_environment("GODOT_AI_MCP_TEST_SET", "v");

	// Act
	const String set = MCPClientManager::expand_vars("a${GODOT_AI_MCP_TEST_SET}b");
	const String missing = MCPClientManager::expand_vars("a${GODOT_AI_MCP_TEST_UNSET}b");
	const String fallback = MCPClientManager::expand_vars("${GODOT_AI_MCP_TEST_UNSET:-d}");
	const String unterminated = MCPClientManager::expand_vars("x${OPEN");
	OS::get_singleton()->unset_environment("GODOT_AI_MCP_TEST_SET");

	// Assert
	CHECK(set == "avb");
	CHECK(missing == "ab");
	CHECK(fallback == "d");
	CHECK(unterminated == "x${OPEN");
}

TEST_CASE("[AI][MCPConfig] Invalid entries get per-server errors and invalid JSON fails") {
	// Arrange
	const String json = "{\"mcpServers\": {\"nocmd\": {\"args\": []}, \"legacy\": {\"type\": \"sse\", \"url\": \"http://x\"}, \"badurl\": {\"type\": \"http\", \"url\": \"ftp://x\"}, \"weird\": 5}}";
	Vector<MCPClientManager::ServerConfig> servers;
	Vector<MCPClientManager::ServerConfig> none;
	String error;
	String parse_error;

	// Act
	const Error err = MCPClientManager::parse_config(json, servers, error);
	const Error bad = MCPClientManager::parse_config("{not json", none, parse_error);

	// Assert
	REQUIRE(err == OK);
	REQUIRE(servers.size() == 4);
	for (const MCPClientManager::ServerConfig &c : servers) {
		CHECK_FALSE(c.error.is_empty());
	}
	CHECK(bad == ERR_PARSE_ERROR);
	CHECK_FALSE(parse_error.is_empty());
}

TEST_CASE("[AI][MCPConfig] Reload creates an empty default config when the file is missing") {
	// Arrange
	const String dir = TestUtils::get_temp_path("ai_mcp_client_default_config");
	DirAccess::make_dir_recursive_absolute(dir);
	const String path = dir.path_join("mcp_servers.json");
	if (FileAccess::exists(path)) {
		DirAccess::remove_absolute(path);
	}
	ai_set_data_dir_override(dir);
	MCPClientManager *manager = memnew(MCPClientManager);

	// Act
	const Error err = manager->reload();

	// Assert
	CHECK(err == OK);
	CHECK(manager->get_config_path() == path);
	CHECK(FileAccess::exists(path));
	CHECK(manager->get_status().is_empty());
	CHECK(manager->get_config_error().is_empty());

	memdelete(manager);
	ai_set_data_dir_override(String());
	DirAccess::remove_absolute(path);
}

TEST_CASE("[AI][MCPConfig] Server with an invalid entry reports an error status without starting") {
	// Arrange
	MCPClientManager *manager = memnew(MCPClientManager);

	// Act
	const Error err = manager->apply_config("{\"mcpServers\": {\"broken\": {\"type\": \"sse\", \"url\": \"http://x\"}, \"off\": {\"command\": \"x\", \"disabled\": true}}}");
	const Dictionary broken = status_of(manager, "broken");
	const Dictionary off = status_of(manager, "off");

	// Assert
	CHECK(err == OK);
	CHECK(String(broken["state"]) == "error");
	CHECK(String(broken["transport"]) == "sse");
	CHECK_FALSE(String(broken["error"]).is_empty());
	CHECK(String(off["state"]) == "stopped");
	CHECK(manager->get_client("off").is_null());

	memdelete(manager);
}

// ---------------------------------------------------------------------------------------------------------
// Stdio integration (spawns python3 with tests/support/fake_mcp_stdio_server.py).

TEST_CASE("[AI][MCPClient] Unknown stdio command fails with a command not found error") {
	// Arrange
	Ref<MCPClient> client;
	client.instantiate();
	client->set_transport(memnew(MCPStdioTransport("godot-ai-no-such-command-xyz", Vector<String>(), Dictionary())));

	// Act
	const Error err = client->connect_to_server();

	// Assert
	CHECK(err != OK);
	CHECK(client->get_state() == MCPClient::STATE_ERROR);
	CHECK(client->get_error().contains("Command not found"));
}

TEST_CASE("[AI][MCPClient] Stdio server lists paged tools, answers calls and pings, and shuts down cleanly") {
	const String python = MCPClient::resolve_command("python3");
	const String script = fixture_server_path();
	if (python.is_empty() || script.is_empty()) {
		MESSAGE("Skipping: python3 or the fake MCP server fixture is not available.");
		return;
	}

	// Arrange
	Vector<String> args;
	args.push_back(script);
	MCPStdioTransport *transport = memnew(MCPStdioTransport("python3", args, Dictionary()));
	Ref<MCPClient> client;
	client.instantiate();
	client->set_server_name("fake");
	client->set_transport(transport);
	ResultCollector echo;
	ResultCollector add;
	ResultCollector ping;

	// Act
	const Error err = client->connect_to_server();
	const ProcessID pid = transport->get_pid();
	const bool ready = poll_until(client.ptr(), [&]() { return client->get_state() == MCPClient::STATE_READY || client->get_state() == MCPClient::STATE_ERROR; });
	Dictionary echo_args;
	echo_args["text"] = String::utf8("héllo");
	client->call_tool("echo", echo_args, callable_mp(&echo, &ResultCollector::on_done));
	Dictionary add_args;
	add_args["a"] = 2.0;
	add_args["b"] = 40.0;
	client->call_tool("add", add_args, callable_mp(&add, &ResultCollector::on_done));
	const bool answered = poll_until(client.ptr(), [&]() { return echo.calls == 1 && add.calls == 1; });
	client->call_tool("ping_status", Dictionary(), callable_mp(&ping, &ResultCollector::on_done));
	const bool pinged = poll_until(client.ptr(), [&]() { return ping.calls == 1; });
	const String log = client->get_log();
	client->disconnect_from_server();
	MCPStdioTransport::finish_shutdowns();

	// Assert
	REQUIRE(err == OK);
	REQUIRE(ready);
	REQUIRE_MESSAGE(client->get_error().is_empty(), client->get_error());
	CHECK(client->get_tools().size() == 4); // Two pages.
	CHECK(answered);
	CHECK(String(echo.last["text"]) == String::utf8("héllo"));
	CHECK_FALSE(bool(echo.last["is_error"]));
	CHECK(String(add.last["text"]) == "42");
	CHECK(int(Dictionary(add.last["structured"])["sum"]) == 42);
	CHECK(pinged);
	CHECK(String(ping.last["text"]) == "pong received");
	CHECK(log.contains("fake-mcp: initialized"));
	CHECK_FALSE(OS::get_singleton()->is_process_running(pid));
	CHECK(client->get_state() == MCPClient::STATE_DISCONNECTED);
}

TEST_CASE("[AI][MCPClientManager] Stdio server tools are registered, callable through the registry and removed on stop") {
	const String python = MCPClient::resolve_command("python3");
	const String script = fixture_server_path();
	if (python.is_empty() || script.is_empty()) {
		MESSAGE("Skipping: python3 or the fake MCP server fixture is not available.");
		return;
	}

	// Arrange
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	REQUIRE(registry != nullptr);
	MCPClientManager *manager = memnew(MCPClientManager);
	manager->set_trust_read_only_hints_override(0);
	ResultCollector status_signals;
	manager->connect("status_changed", callable_mp(&status_signals, &ResultCollector::on_signal));
	const String config = "{\"mcpServers\": {\"fake server\": {\"command\": \"python3\", \"args\": [" + JSON::stringify(script) + "]}}}";
	ResultCollector echo;

	// Act
	const Error err = manager->apply_config(config);
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + 10000;
	while (String(status_of(manager, "fake server")["state"]) != "ready" && OS::get_singleton()->get_ticks_msec() < deadline) {
		manager->poll();
		OS::get_singleton()->delay_usec(2000);
	}
	manager->poll(); // Registers the tools.
	const Dictionary status = status_of(manager, "fake server");
	const Ref<AITool> echo_tool = registry->get_tool("mcp__fake_server__echo");
	const Ref<AITool> add_tool = registry->get_tool("mcp__fake_server__add");
	if (echo_tool.is_valid()) {
		Dictionary args;
		args["text"] = "via registry";
		echo_tool->execute_async(args, AIToolContext(), callable_mp(&echo, &ResultCollector::on_done));
		const uint64_t call_deadline = OS::get_singleton()->get_ticks_msec() + 10000;
		while (echo.calls == 0 && OS::get_singleton()->get_ticks_msec() < call_deadline) {
			manager->poll();
			OS::get_singleton()->delay_usec(2000);
		}
	}
	manager->stop_all();

	// Assert
	CHECK(err == OK);
	CHECK(String(status["state"]) == "ready");
	CHECK(int(status["tool_count"]) == 4);
	CHECK(String(status["transport"]) == "stdio");
	REQUIRE(echo_tool.is_valid());
	REQUIRE(add_tool.is_valid());
	CHECK(echo_tool->get_description().begins_with("[fake server] "));
	CHECK(add_tool->get_risk() == AIRisk::EXECUTE); // readOnlyHint is not trusted by default.
	CHECK(echo.calls == 1);
	CHECK(String(echo.last["text"]) == "via registry");
	CHECK(status_signals.calls >= 2);
	CHECK_FALSE(registry->has_tool("mcp__fake_server__echo"));
	CHECK(manager->get_status().is_empty());

	memdelete(manager);
}

TEST_CASE("[AI][MCPClientManager] Crashed stdio server is reconnected and its tools come back") {
	const String python = MCPClient::resolve_command("python3");
	const String script = fixture_server_path();
	if (python.is_empty() || script.is_empty()) {
		MESSAGE("Skipping: python3 or the fake MCP server fixture is not available.");
		return;
	}

	// Arrange
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	MCPClientManager *manager = memnew(MCPClientManager);
	manager->apply_config("{\"mcpServers\": {\"crashy\": {\"command\": \"python3\", \"args\": [" + JSON::stringify(script) + "]}}}");
	const uint64_t ready_deadline = OS::get_singleton()->get_ticks_msec() + 10000;
	while (int(status_of(manager, "crashy")["tool_count"]) != 4 && OS::get_singleton()->get_ticks_msec() < ready_deadline) {
		manager->poll();
		OS::get_singleton()->delay_usec(2000);
	}
	REQUIRE(registry->has_tool("mcp__crashy__exit"));
	const Ref<MCPClient> first_client = manager->get_client("crashy");
	ResultCollector crash;

	// Act
	registry->get_tool("mcp__crashy__exit")->execute_async(Dictionary(), AIToolContext(), callable_mp(&crash, &ResultCollector::on_done));
	bool saw_reconnecting = false;
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + 15000;
	while (OS::get_singleton()->get_ticks_msec() < deadline) {
		manager->poll();
		const Dictionary status = status_of(manager, "crashy");
		if (String(status["state"]) == "connecting" && manager->get_client("crashy").is_null()) {
			saw_reconnecting = true;
		}
		if (saw_reconnecting && int(status["tool_count"]) == 4) {
			break;
		}
		OS::get_singleton()->delay_usec(2000);
	}
	const Ref<MCPClient> second_client = manager->get_client("crashy");
	const bool tools_back = registry->has_tool("mcp__crashy__echo");
	manager->stop_all();

	// Assert
	CHECK(crash.calls == 1);
	CHECK(bool(crash.last["is_error"]));
	CHECK(saw_reconnecting);
	CHECK(second_client.is_valid());
	CHECK(second_client != first_client);
	CHECK(tools_back);
	CHECK(first_client->get_error().contains("exited"));

	memdelete(manager);
}

// Calls one tool on a ready client and returns its text ("" when it did not answer in time).
static String call_tool_text(MCPClient *p_client, const String &p_tool, const Dictionary &p_args) {
	ResultCollector collector;
	p_client->call_tool(p_tool, p_args, callable_mp(&collector, &ResultCollector::on_done));
	poll_until(p_client, [&]() { return collector.calls > 0; });
	return collector.calls > 0 ? String(collector.last["text"]) : String();
}

TEST_CASE("[AI][MCPClient] Stdio server gets its configured env but not the editor's provider keys") {
	const String python = MCPClient::resolve_command("python3");
	const String script = fixture_server_path();
	if (python.is_empty() || script.is_empty()) {
		MESSAGE("Skipping: python3 or the fake MCP server fixture is not available.");
		return;
	}

	// Arrange
	OS *os = OS::get_singleton();
	const String inherited_key = "DEEPSEEK_API_KEY"; // Not in the server config: must not reach the server.
	const String configured_key = "GEMINI_API_KEY"; // Listed in the server config: passed with that value.
	const bool had_inherited = os->has_environment(inherited_key);
	const String saved_inherited = had_inherited ? os->get_environment(inherited_key) : String();
	const bool had_configured = os->has_environment(configured_key);
	const String saved_configured = had_configured ? os->get_environment(configured_key) : String();
	os->set_environment(inherited_key, "editor-dummy-key");
	os->set_environment(configured_key, "editor-dummy-key");
	Dictionary env;
	env["FAKE_MCP_CONFIGURED"] = "from-config";
	env[configured_key] = "configured-dummy-key";
	Vector<String> args;
	args.push_back(script);
	Ref<MCPClient> client;
	client.instantiate();
	client->set_transport(memnew(MCPStdioTransport("python3", args, env)));

	// Act
	client->connect_to_server();
	const bool ready = poll_until(client.ptr(), [&]() { return client->get_state() == MCPClient::STATE_READY || client->get_state() == MCPClient::STATE_ERROR; });
	Dictionary ask;
	ask["name"] = "FAKE_MCP_CONFIGURED";
	const String seen_configured_var = call_tool_text(client.ptr(), "get_env", ask);
	ask["name"] = inherited_key;
	const String seen_inherited_key = call_tool_text(client.ptr(), "get_env", ask);
	ask["name"] = configured_key;
	const String seen_configured_key = call_tool_text(client.ptr(), "get_env", ask);
	const bool editor_env_untouched = !os->has_environment("FAKE_MCP_CONFIGURED") && os->get_environment(configured_key) == "editor-dummy-key";
	client->disconnect_from_server();
	MCPStdioTransport::finish_shutdowns();
	if (had_inherited) {
		os->set_environment(inherited_key, saved_inherited);
	} else {
		os->unset_environment(inherited_key);
	}
	if (had_configured) {
		os->set_environment(configured_key, saved_configured);
	} else {
		os->unset_environment(configured_key);
	}

	// Assert
	REQUIRE(ready);
	CHECK(seen_configured_var == "from-config");
	CHECK(seen_inherited_key == "<unset>");
	CHECK(seen_configured_key == "configured-dummy-key");
	CHECK(editor_env_untouched);
}

TEST_CASE("[AI][MCPClientManager] Stop all returns at once when a stdio server ignores stdin EOF") {
	const String python = MCPClient::resolve_command("python3");
	const String script = fixture_server_path();
	if (python.is_empty() || script.is_empty()) {
		MESSAGE("Skipping: python3 or the fake MCP server fixture is not available.");
		return;
	}

	// Arrange
	MCPClientManager *manager = memnew(MCPClientManager);
	manager->apply_config("{\"mcpServers\": {\"stubborn\": {\"command\": \"python3\", \"args\": [" + JSON::stringify(script) + ", \"--ignore-eof\"]}}}");
	const uint64_t ready_deadline = OS::get_singleton()->get_ticks_msec() + 10000;
	while (String(status_of(manager, "stubborn")["state"]) != "ready" && OS::get_singleton()->get_ticks_msec() < ready_deadline) {
		manager->poll();
		OS::get_singleton()->delay_usec(2000);
	}
	const Ref<MCPClient> client = manager->get_client("stubborn");
	REQUIRE(client.is_valid());
	const int pid = call_tool_text(client.ptr(), "get_pid", Dictionary()).to_int();
	REQUIRE(pid > 0);

	// Act
	const uint64_t start = OS::get_singleton()->get_ticks_usec();
	manager->stop_all();
	const uint64_t stop_usec = OS::get_singleton()->get_ticks_usec() - start;
	MCPStdioTransport::finish_shutdowns();
	const bool still_running = OS::get_singleton()->is_process_running(pid);
	memdelete(manager);

	// Assert
	CHECK_MESSAGE(stop_usec < 50000, vformat("stop_all() took %d ms", int(stop_usec / 1000)));
	CHECK_FALSE(still_running);
}

// ---------------------------------------------------------------------------------------------------------
// Streamable HTTP. Needs the real AIHttpStream (W1): skipped while it is a stub.

static bool http_stream_implemented() {
	Ref<AIHttpStream> probe;
	probe.instantiate();
	probe->set_threaded(false);
	AIHttpRequest request;
	request.url = "http://127.0.0.1:9/";
	request.timeout_ms = 1000;
	probe->start(request);
	LocalVector<AIHttpEvent> events;
	probe->drain(events);
	probe->cancel();
	for (const AIHttpEvent &ev : events) {
		if (ev.type == AIHttpEvent::FAILED && ev.error.contains("not implemented")) {
			return false;
		}
	}
	return true;
}

static bool has_header(const FakeHTTPServer::Received &p_request, const String &p_line) {
	for (const String &h : p_request.headers) {
		if (h.to_lower() == p_line.to_lower()) {
			return true;
		}
	}
	return false;
}

TEST_CASE("[AI][MCPClient][NeedsHttp] Streamable HTTP keeps the session, sends version headers and reads SSE answers") {
	if (!http_stream_implemented()) {
		MESSAGE("Skipping: AIHttpStream is not implemented yet.");
		return;
	}

	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	FakeHTTPServer::Response init;
	init.headers.push_back("Content-Type: application/json");
	init.headers.push_back("Mcp-Session-Id: sess-1");
	init.body_parts.push_back(INIT_RESULT);
	server.add_response(init);
	FakeHTTPServer::Response accepted;
	accepted.status = 202;
	server.add_response(accepted);
	FakeHTTPServer::Response list;
	list.headers.push_back("Content-Type: text/event-stream");
	list.body_parts.push_back("event: message\ndata: {\"jsonrpc\":\"2.0\",\"id\":2,");
	list.body_parts.push_back("\"result\":{\"tools\":[{\"name\":\"echo\"}]}}\n\n");
	server.add_response(list);
	FakeHTTPServer::Response call;
	call.headers.push_back("Content-Type: application/json");
	call.body_parts.push_back("{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"pong\"}]}}");
	server.add_response(call);

	Dictionary headers;
	headers["X-Test"] = "1";
	MCPHttpTransport *transport = memnew(MCPHttpTransport(server.get_base_url() + "/mcp", headers));
	transport->set_threaded(false);
	Ref<MCPClient> client;
	client.instantiate();
	client->set_transport(transport);
	ResultCollector collector;

	// Act
	client->connect_to_server();
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + 10000;
	bool called = false;
	while (OS::get_singleton()->get_ticks_msec() < deadline && collector.calls == 0 && client->get_state() != MCPClient::STATE_ERROR) {
		server.poll();
		client->poll();
		if (!called && client->get_state() == MCPClient::STATE_READY) {
			called = true;
			client->call_tool("echo", Dictionary(), callable_mp(&collector, &ResultCollector::on_done));
		}
		OS::get_singleton()->delay_usec(1000);
	}
	const Vector<FakeHTTPServer::Received> received = server.get_received();
	client->disconnect_from_server();
	server.stop();

	// Assert
	REQUIRE_MESSAGE(client->get_error().is_empty(), client->get_error());
	CHECK(client->get_tools().size() == 1);
	CHECK(collector.calls == 1);
	CHECK(String(collector.last["text"]) == "pong");
	REQUIRE(received.size() == 4);
	CHECK(received[0].body.contains("\"initialize\""));
	CHECK(has_header(received[0], "Accept: application/json, text/event-stream"));
	CHECK(has_header(received[0], "X-Test: 1"));
	CHECK_FALSE(has_header(received[0], "Mcp-Session-Id: sess-1"));
	CHECK(received[1].body.contains("notifications/initialized"));
	CHECK(has_header(received[1], "Mcp-Session-Id: sess-1"));
	CHECK(has_header(received[1], "MCP-Protocol-Version: 2025-11-25"));
	CHECK(received[2].body.contains("tools/list"));
	CHECK(has_header(received[3], "Mcp-Session-Id: sess-1"));
}

TEST_CASE("[AI][MCPClient][NeedsHttp] HTTP error status fails the matching request") {
	if (!http_stream_implemented()) {
		MESSAGE("Skipping: AIHttpStream is not implemented yet.");
		return;
	}

	// Arrange
	FakeHTTPServer server;
	REQUIRE(server.start() == OK);
	FakeHTTPServer::Response failure;
	failure.status = 401;
	failure.body_parts.push_back("unauthorized");
	server.add_response(failure);
	MCPHttpTransport *transport = memnew(MCPHttpTransport(server.get_base_url() + "/mcp", Dictionary()));
	transport->set_threaded(false);
	Ref<MCPClient> client;
	client.instantiate();
	client->set_transport(transport);

	// Act
	client->connect_to_server();
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + 10000;
	while (OS::get_singleton()->get_ticks_msec() < deadline && client->get_state() == MCPClient::STATE_CONNECTING) {
		server.poll();
		client->poll();
		OS::get_singleton()->delay_usec(1000);
	}
	server.stop();

	// Assert
	CHECK(client->get_state() == MCPClient::STATE_ERROR);
	CHECK(client->get_error().contains("401"));
}

} // namespace TestMCPClient
