/**************************************************************************/
/*  test_ai_assistant_core.h                                              */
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

#include "../core/ai_approval_policy.h"
#include "../core/ai_ops_executor.h"
#include "../core/ai_tool_registry.h"
#include "../core/tools/ai_echo_tool.h"
#include "../net/sse_parser.h"

#include "core/object/callable_mp.h"
#include "tests/test_macros.h"

namespace TestAIAssistantCore {

class OpResultCollector : public Object {
public:
	int calls = 0;
	Dictionary last_result;
	void on_done(uint64_t p_id, const Dictionary &p_result) {
		calls++;
		last_result = p_result;
	}
};

TEST_CASE("[AI][Core] Echo tool through the executor returns its input") {
	// Arrange
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	REQUIRE(registry != nullptr);
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	REQUIRE(executor != nullptr);
	registry->register_tool(memnew(AIEchoTool));
	OpResultCollector collector;
	Dictionary args;
	args["text"] = "hello";

	// Act
	executor->submit("echo", args, "test", callable_mp(&collector, &OpResultCollector::on_done));
	executor->poll(1000000);

	// Assert
	CHECK(collector.calls == 1);
	CHECK_FALSE(bool(collector.last_result["is_error"]));
	CHECK(String(collector.last_result["text"]) == "hello");

	registry->unregister_tool("echo");
}

TEST_CASE("[AI][Core] Unknown tool finishes with an error result") {
	// Arrange
	OpResultCollector collector;

	// Act
	AIOpsExecutor::get_singleton()->submit("no_such_tool", Dictionary(), "test", callable_mp(&collector, &OpResultCollector::on_done));
	AIOpsExecutor::get_singleton()->poll(1000000);

	// Assert
	CHECK(collector.calls == 1);
	CHECK(bool(collector.last_result["is_error"]));
}

TEST_CASE("[AI][Core] Registry rejects invalid tool names") {
	CHECK(AIToolRegistry::is_valid_tool_name("node_add"));
	CHECK(AIToolRegistry::is_valid_tool_name("mcp__github__create-issue"));
	CHECK_FALSE(AIToolRegistry::is_valid_tool_name(""));
	CHECK_FALSE(AIToolRegistry::is_valid_tool_name("has space"));
	CHECK_FALSE(AIToolRegistry::is_valid_tool_name("dotted.name"));
}

TEST_CASE("[AI][Core] Approval policy asks for file writes in auto_undoable mode") {
	CHECK(AIApprovalPolicy::decide(AIApprovalMode::AUTO_UNDOABLE, AIRisk::READ) == AIApprovalDecision::ALLOW);
	CHECK(AIApprovalPolicy::decide(AIApprovalMode::AUTO_UNDOABLE, AIRisk::EDIT_UNDOABLE) == AIApprovalDecision::ALLOW);
	CHECK(AIApprovalPolicy::decide(AIApprovalMode::AUTO_UNDOABLE, AIRisk::WRITE_FS) == AIApprovalDecision::ASK);
	CHECK(AIApprovalPolicy::decide(AIApprovalMode::ASK_ALWAYS, AIRisk::EDIT_UNDOABLE) == AIApprovalDecision::ASK);
	CHECK(AIApprovalPolicy::decide(AIApprovalMode::AUTO_EXCEPT_DESTRUCTIVE, AIRisk::DESTRUCTIVE) == AIApprovalDecision::ASK);
}

TEST_CASE("[AI][Core] Runtime-only tools run automatically except in ask_always mode") {
	// Arrange
	const AIRisk risk = AIRisk::RUNTIME;

	// Act
	const AIApprovalDecision ask_always = AIApprovalPolicy::decide(AIApprovalMode::ASK_ALWAYS, risk);
	const AIApprovalDecision auto_undoable = AIApprovalPolicy::decide(AIApprovalMode::AUTO_UNDOABLE, risk);
	const AIApprovalDecision auto_except = AIApprovalPolicy::decide(AIApprovalMode::AUTO_EXCEPT_DESTRUCTIVE, risk);

	// Assert
	CHECK(ask_always == AIApprovalDecision::ASK);
	CHECK(auto_undoable == AIApprovalDecision::ALLOW);
	CHECK(auto_except == AIApprovalDecision::ALLOW);
	CHECK(String(ai_risk_to_string(risk)) == "runtime");
}

TEST_CASE("[AI][Core] Tool needing approval is denied when no approval UI is connected") {
	// Arrange: a tool that writes files needs approval in the default mode.
	class WriteTool : public AITool {
	public:
		virtual String get_name() const override { return "test_write"; }
		virtual AIRisk get_risk() const override { return AIRisk::WRITE_FS; }
		virtual AIToolResult execute(const Dictionary &p_args, const AIToolContext &p_context) override { return AIToolResult::ok("written"); }
	};
	AIToolRegistry::get_singleton()->register_tool(memnew(WriteTool));
	AIOpsExecutor::get_singleton()->set_approval_mode(AIApprovalMode::AUTO_UNDOABLE);
	OpResultCollector collector;

	// Act
	AIOpsExecutor::get_singleton()->submit("test_write", Dictionary(), "test", callable_mp(&collector, &OpResultCollector::on_done));
	AIOpsExecutor::get_singleton()->poll(1000000);

	// Assert
	CHECK(collector.calls == 1);
	CHECK(bool(collector.last_result["is_error"]));
	AIToolRegistry::get_singleton()->unregister_tool("test_write");
}

TEST_CASE("[AI][SSE] Event split across feeds is parsed once complete") {
	// Arrange
	SSEParser parser;
	const char *part1 = "event: message_start\r\nda";
	const char *part2 = "ta: {\"a\":1}\r\n\r\ndata: x\n";

	// Act
	parser.feed((const uint8_t *)part1, strlen(part1));
	const bool after_first = parser.has_event();
	parser.feed((const uint8_t *)part2, strlen(part2));

	// Assert
	CHECK_FALSE(after_first);
	REQUIRE(parser.has_event());
	const SSEEvent ev = parser.pop_event();
	CHECK(ev.event == "message_start");
	CHECK(ev.data == "{\"a\":1}");
	CHECK_FALSE(parser.has_event()); // "data: x" has no blank line yet.
	parser.finish();
	REQUIRE(parser.has_event());
	CHECK(parser.pop_event().data == "x");
}

TEST_CASE("[AI][Types] Tool result converts to MCP content and back") {
	// Arrange
	AIToolResult r = AIToolResult::ok("done");
	Dictionary img;
	img["media_type"] = "image/png";
	img["data"] = "AAAA";
	r.images.push_back(img);

	// Act
	const Dictionary mcp = r.to_mcp();
	const AIToolResult back = AIToolResult::from_mcp(mcp);

	// Assert
	CHECK(Array(mcp["content"]).size() == 2);
	CHECK(back.text == "done");
	CHECK(back.images.size() == 1);
	CHECK_FALSE(back.is_error);
}

} // namespace TestAIAssistantCore
