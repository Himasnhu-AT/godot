/**************************************************************************/
/*  test_mcp_protocol.h                                                   */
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

#include "../core/ai_ops_executor.h"
#include "../core/ai_tool_registry.h"
#include "../core/tools/ai_echo_tool.h"
#include "../mcp/mcp_protocol.h"

#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "tests/test_macros.h"

namespace TestMCPProtocol {

static Dictionary make_initialize(const Variant &p_id, const String &p_version) {
	Dictionary client_info;
	client_info["name"] = "test-client";
	client_info["version"] = "1.0";
	Dictionary params;
	params["protocolVersion"] = p_version;
	params["capabilities"] = Dictionary();
	params["clientInfo"] = client_info;
	return MCPJsonRpc::make_request(p_id, "initialize", params);
}

// Creates a session and returns its id.
static String open_session(MCPProtocol &p_protocol) {
	const MCPProtocol::Result r = p_protocol.handle_message(make_initialize(1, MCP_LATEST_PROTOCOL_VERSION), String());
	return r.session_id;
}

class RemoteTool : public AITool {
public:
	virtual String get_name() const override { return "mcp__remote__thing"; }
};

TEST_CASE("[AI][MCPProtocol] Initialize with a supported older version answers that version") {
	// Arrange
	MCPProtocol protocol;

	// Act
	const MCPProtocol::Result r = protocol.handle_message(make_initialize(1, "2025-06-18"), String());

	// Assert
	CHECK(r.kind == MCPProtocol::RESULT_RESPONSE);
	CHECK_FALSE(r.session_id.is_empty());
	CHECK(protocol.has_session(r.session_id));
	const Dictionary result = r.response["result"];
	CHECK(String(result["protocolVersion"]) == "2025-06-18");
	CHECK(bool(Dictionary(Dictionary(result["capabilities"])["tools"])["listChanged"]));
	CHECK(String(Dictionary(result["serverInfo"])["name"]) == MCP_SERVER_NAME);
	CHECK_FALSE(String(result["instructions"]).is_empty());
}

TEST_CASE("[AI][MCPProtocol] Initialize with an unknown version answers the latest version") {
	// Arrange
	MCPProtocol protocol;

	// Act
	const MCPProtocol::Result r = protocol.handle_message(make_initialize(1, "1999-01-01"), String());

	// Assert
	const Dictionary result = r.response["result"];
	CHECK(String(result["protocolVersion"]) == MCP_LATEST_PROTOCOL_VERSION);
}

TEST_CASE("[AI][MCPProtocol] Integer request id parsed from JSON is echoed as an integer") {
	// Arrange
	MCPProtocol protocol;
	const String session = open_session(protocol);

	// Act
	const MCPProtocol::Result r = protocol.handle_json("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"ping\"}", session);

	// Assert
	CHECK(r.kind == MCPProtocol::RESULT_RESPONSE);
	CHECK(JSON::stringify(r.response).contains("\"id\":7,"));
}

TEST_CASE("[AI][MCPProtocol] Unknown method returns method not found") {
	// Arrange
	MCPProtocol protocol;
	const String session = open_session(protocol);

	// Act
	const MCPProtocol::Result r = protocol.handle_message(MCPJsonRpc::make_request(2, "resources/list"), session);

	// Assert
	CHECK(r.kind == MCPProtocol::RESULT_RESPONSE);
	REQUIRE(r.response.has("error"));
	CHECK(int(Dictionary(r.response["error"])["code"]) == MCP_METHOD_NOT_FOUND);
}

TEST_CASE("[AI][MCPProtocol] Request without a session id is rejected with HTTP 400") {
	// Arrange
	MCPProtocol protocol;

	// Act
	const MCPProtocol::Result r = protocol.handle_message(MCPJsonRpc::make_request(2, "tools/list"), String());

	// Assert
	CHECK(r.kind == MCPProtocol::RESULT_HTTP_ERROR);
	CHECK(r.http_status == 400);
}

TEST_CASE("[AI][MCPProtocol] Request with an unknown session id is rejected with HTTP 404") {
	// Arrange
	MCPProtocol protocol;

	// Act
	const MCPProtocol::Result r = protocol.handle_message(MCPJsonRpc::make_request(2, "tools/list"), "not-a-session");

	// Assert
	CHECK(r.kind == MCPProtocol::RESULT_HTTP_ERROR);
	CHECK(r.http_status == 404);
}

TEST_CASE("[AI][MCPProtocol] Unsupported protocol version header is rejected with HTTP 400") {
	// Arrange
	MCPProtocol protocol;
	const String session = open_session(protocol);

	// Act
	const MCPProtocol::Result r = protocol.handle_message(MCPJsonRpc::make_request(2, "ping"), session, "2020-01-01");

	// Assert
	CHECK(r.kind == MCPProtocol::RESULT_HTTP_ERROR);
	CHECK(r.http_status == 400);
}

TEST_CASE("[AI][MCPProtocol] Batch and malformed bodies are rejected with HTTP 400") {
	// Arrange
	MCPProtocol protocol;

	// Act
	const MCPProtocol::Result batch = protocol.handle_json("[{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}]", String());
	const MCPProtocol::Result garbage = protocol.handle_json("{not json", String());

	// Assert
	CHECK(batch.http_status == 400);
	CHECK(garbage.http_status == 400);
	CHECK(int(Dictionary(garbage.response["error"])["code"]) == MCP_PARSE_ERROR);
}

TEST_CASE("[AI][MCPProtocol] Notification is accepted without a response") {
	// Arrange
	MCPProtocol protocol;
	const String session = open_session(protocol);

	// Act
	const MCPProtocol::Result r = protocol.handle_message(MCPJsonRpc::make_notification("notifications/initialized"), session);

	// Assert
	CHECK(r.kind == MCPProtocol::RESULT_ACCEPTED);
	CHECK(r.http_status == 202);
}

TEST_CASE("[AI][MCPProtocol] Tools list contains echo and hides remote MCP tools") {
	// Arrange
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	REQUIRE(registry != nullptr);
	registry->register_tool(memnew(AIEchoTool));
	registry->register_tool(memnew(RemoteTool));
	MCPProtocol protocol;
	const String session = open_session(protocol);

	// Act
	const MCPProtocol::Result r = protocol.handle_message(MCPJsonRpc::make_request(3, "tools/list"), session);

	// Assert
	const Array tools = Dictionary(r.response["result"])["tools"];
	bool has_echo = false;
	bool has_remote = false;
	for (const Variant &t : tools) {
		const String name = Dictionary(t)["name"];
		has_echo = has_echo || name == "echo";
		has_remote = has_remote || name.begins_with(MCP_REMOTE_TOOL_PREFIX);
	}
	CHECK(has_echo);
	CHECK_FALSE(has_remote);

	registry->unregister_tool("echo");
	registry->unregister_tool("mcp__remote__thing");
}

TEST_CASE("[AI][MCPProtocol] Tools call echo completes with the echoed text") {
	// Arrange
	AIToolRegistry::get_singleton()->register_tool(memnew(AIEchoTool));
	MCPProtocol protocol;
	const String session = open_session(protocol);
	Dictionary args;
	args["text"] = "hi from mcp";
	Dictionary params;
	params["name"] = "echo";
	params["arguments"] = args;

	// Act
	const MCPProtocol::Result r = protocol.handle_message(MCPJsonRpc::make_request(4, "tools/call", params), session);
	AIOpsExecutor::get_singleton()->poll(1000000);

	// Assert
	CHECK(r.kind == MCPProtocol::RESULT_PENDING);
	REQUIRE(protocol.has_completed());
	const MCPProtocol::Completed c = protocol.pop_completed();
	CHECK(c.op_id == r.op_id);
	CHECK(c.session_id == session);
	CHECK(int(c.response["id"]) == 4);
	const Dictionary result = c.response["result"];
	CHECK_FALSE(bool(result["isError"]));
	const Array content = result["content"];
	REQUIRE(content.size() >= 1);
	CHECK(String(Dictionary(content[0])["text"]) == "hi from mcp");

	AIToolRegistry::get_singleton()->unregister_tool("echo");
}

TEST_CASE("[AI][MCPProtocol] Tools call of an unknown tool returns invalid params") {
	// Arrange
	MCPProtocol protocol;
	const String session = open_session(protocol);
	Dictionary params;
	params["name"] = "no_such_tool";

	// Act
	const MCPProtocol::Result r = protocol.handle_message(MCPJsonRpc::make_request(5, "tools/call", params), session);

	// Assert
	CHECK(r.kind == MCPProtocol::RESULT_RESPONSE);
	CHECK(int(Dictionary(r.response["error"])["code"]) == MCP_INVALID_PARAMS);
}

TEST_CASE("[AI][MCPProtocol] Cancelled notification turns a queued call into a cancellation error") {
	// Arrange
	AIToolRegistry::get_singleton()->register_tool(memnew(AIEchoTool));
	MCPProtocol protocol;
	const String session = open_session(protocol);
	Dictionary params;
	params["name"] = "echo";
	protocol.handle_message(MCPJsonRpc::make_request(6, "tools/call", params), session);
	Dictionary cancel_params;
	cancel_params["requestId"] = 6;

	// Act
	protocol.handle_message(MCPJsonRpc::make_notification("notifications/cancelled", cancel_params), session);
	AIOpsExecutor::get_singleton()->poll(1000000);

	// Assert
	REQUIRE(protocol.has_completed());
	const Dictionary response = protocol.pop_completed().response;
	CHECK(int(Dictionary(response["error"])["code"]) == MCP_REQUEST_CANCELLED);

	AIToolRegistry::get_singleton()->unregister_tool("echo");
}

TEST_CASE("[AI][MCPProtocol] Ended session no longer accepts requests") {
	// Arrange
	MCPProtocol protocol;
	const String session = open_session(protocol);

	// Act
	const bool ended = protocol.end_session(session);
	const MCPProtocol::Result r = protocol.handle_message(MCPJsonRpc::make_request(2, "ping"), session);

	// Assert
	CHECK(ended);
	CHECK(r.http_status == 404);
}

class GrantProbe : public Object {
public:
	int approval_calls = 0;
	uint64_t last_approval_id = 0;
	void on_approval(uint64_t p_id, const Dictionary &p_info) {
		approval_calls++;
		last_approval_id = p_id;
	}
};

class GrantWriteTool : public AITool {
public:
	virtual String get_name() const override { return "test_grant_write"; }
	virtual AIRisk get_risk() const override { return AIRisk::WRITE_FS; }
	virtual AIToolResult execute(const Dictionary &p_args, const AIToolContext &p_context) override { return AIToolResult::ok("written"); }
};

TEST_CASE("[AI][MCPProtocol] Ending a session forgets its approve-for-session grants") {
	// Arrange
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	AIToolRegistry::get_singleton()->register_tool(memnew(GrantWriteTool));
	executor->set_approval_mode(AIApprovalMode::AUTO_UNDOABLE);
	GrantProbe probe;
	const Callable on_approval = callable_mp(&probe, &GrantProbe::on_approval);
	executor->connect(SNAME("approval_requested"), on_approval);
	MCPProtocol protocol;
	const String session = open_session(protocol);
	const String origin = "mcp:" + session;
	executor->submit("test_grant_write", Dictionary(), origin);
	executor->poll(1000000);
	executor->resolve_approval(probe.last_approval_id, true, true);

	// Act
	protocol.end_session(session);
	executor->submit("test_grant_write", Dictionary(), origin);
	executor->poll(1000000);
	const int approvals = probe.approval_calls;
	executor->resolve_approval(probe.last_approval_id, false);

	// Assert
	CHECK(approvals == 2);

	executor->disconnect(SNAME("approval_requested"), on_approval);
	executor->clear_session_grants();
	AIToolRegistry::get_singleton()->unregister_tool("test_grant_write");
}

} // namespace TestMCPProtocol
