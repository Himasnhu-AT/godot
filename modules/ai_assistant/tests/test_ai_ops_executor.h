/**************************************************************************/
/*  test_ai_ops_executor.h                                                */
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

#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "tests/test_macros.h"

namespace TestAIOpsExecutor {

class ExecutorProbe : public Object {
public:
	int done_calls = 0;
	Dictionary last_result;
	int approval_calls = 0;
	uint64_t last_approval_id = 0;
	Dictionary last_approval_info;
	Callable pending_done; // Async completion handed to the test.

	void on_done(uint64_t p_id, const Dictionary &p_result) {
		done_calls++;
		last_result = p_result;
	}
	void on_approval(uint64_t p_id, const Dictionary &p_info) {
		approval_calls++;
		last_approval_id = p_id;
		last_approval_info = p_info;
	}
};

class CountingWriteTool : public AITool {
public:
	int runs = 0;
	virtual String get_name() const override { return "test_exec_write"; }
	virtual AIRisk get_risk() const override { return AIRisk::WRITE_FS; }
	virtual Dictionary get_input_schema() const override {
		Dictionary props;
		props["path"] = make_property("string", "Where to write.");
		return make_schema(props, { "path" });
	}
	virtual AIToolResult execute(const Dictionary &p_args, const AIToolContext &p_context) override {
		runs++;
		return AIToolResult::ok("written");
	}
};

class DeferredAsyncTool : public AITool {
public:
	ExecutorProbe *probe = nullptr;
	virtual String get_name() const override { return "test_exec_async"; }
	virtual bool is_async() const override { return true; }
	virtual void execute_async(const Dictionary &p_args, const AIToolContext &p_context, const Callable &p_done) override {
		probe->pending_done = p_done;
	}
};

struct ExecutorFixture {
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	ExecutorProbe probe;
	Ref<CountingWriteTool> write_tool;

	ExecutorFixture(bool p_connect_approval = true) {
		write_tool.instantiate();
		registry->register_tool(write_tool);
		executor->set_approval_mode(AIApprovalMode::AUTO_UNDOABLE);
		executor->clear_session_grants();
		if (p_connect_approval) {
			executor->connect(SNAME("approval_requested"), callable_mp(&probe, &ExecutorProbe::on_approval));
		}
	}

	uint64_t submit_write() {
		Dictionary args;
		args["path"] = "res://x.txt";
		return executor->submit("test_exec_write", args, "test", callable_mp(&probe, &ExecutorProbe::on_done));
	}

	~ExecutorFixture() {
		const Callable approval = callable_mp(&probe, &ExecutorProbe::on_approval);
		if (executor->is_connected(SNAME("approval_requested"), approval)) {
			executor->disconnect(SNAME("approval_requested"), approval);
		}
		executor->clear_session_grants();
		executor->set_approval_timeout_usec(120 * 1000000ULL);
		executor->set_approval_mode(AIApprovalMode::AUTO_UNDOABLE);
		registry->unregister_tool("test_exec_write");
		registry->unregister_tool("test_exec_async");
		executor->poll(1000000); // Drain anything left over.
	}
};

TEST_CASE("[AI][Executor] Approved file write runs the tool once") {
	// Arrange
	ExecutorFixture f;

	// Act
	const uint64_t id = f.submit_write();
	f.executor->poll(1000000);
	const int runs_before_approval = f.write_tool->runs;
	f.executor->resolve_approval(id, true);

	// Assert
	CHECK(runs_before_approval == 0);
	CHECK(f.probe.approval_calls == 1);
	CHECK(f.probe.last_approval_id == id);
	CHECK(String(f.probe.last_approval_info["tool"]) == "test_exec_write");
	CHECK(String(f.probe.last_approval_info["risk"]) == "write_fs");
	CHECK(f.write_tool->runs == 1);
	CHECK(f.probe.done_calls == 1);
	CHECK_FALSE(bool(f.probe.last_result["is_error"]));
}

TEST_CASE("[AI][Executor] Declined approval finishes with an error and does not run the tool") {
	// Arrange
	ExecutorFixture f;

	// Act
	const uint64_t id = f.submit_write();
	f.executor->poll(1000000);
	f.executor->resolve_approval(id, false);

	// Assert
	CHECK(f.write_tool->runs == 0);
	CHECK(f.probe.done_calls == 1);
	CHECK(bool(f.probe.last_result["is_error"]));
}

TEST_CASE("[AI][Executor] Remember for session skips the next approval of the same tool") {
	// Arrange
	ExecutorFixture f;
	const uint64_t first = f.submit_write();
	f.executor->poll(1000000);
	f.executor->resolve_approval(first, true, true);

	// Act
	f.submit_write();
	f.executor->poll(1000000);

	// Assert
	CHECK(f.probe.approval_calls == 1);
	CHECK(f.write_tool->runs == 2);
	CHECK(f.probe.done_calls == 2);
}

TEST_CASE("[AI][Executor] Session grant from one origin does not approve calls from another origin") {
	// Arrange
	ExecutorFixture f;
	Dictionary args;
	args["path"] = "res://x.txt";
	const uint64_t chat_call = f.executor->submit("test_exec_write", args, "chat", callable_mp(&f.probe, &ExecutorProbe::on_done));
	f.executor->poll(1000000);
	f.executor->resolve_approval(chat_call, true, true);

	// Act
	f.executor->submit("test_exec_write", args, "mcp:session1", callable_mp(&f.probe, &ExecutorProbe::on_done));
	f.executor->poll(1000000);
	f.executor->submit("test_exec_write", args, "chat", callable_mp(&f.probe, &ExecutorProbe::on_done));
	f.executor->poll(1000000);

	// Assert
	CHECK(f.probe.approval_calls == 2); // The chat call and the MCP call; the second chat call is granted.
	CHECK(String(f.probe.last_approval_info["origin"]) == "mcp:session1");
	CHECK(f.write_tool->runs == 2);
}

TEST_CASE("[AI][Executor] Clearing one origin's grants keeps the other origins' grants") {
	// Arrange
	ExecutorFixture f;
	Dictionary args;
	args["path"] = "res://x.txt";
	const String origins[] = { "chat", "mcp:session1" };
	for (const String &origin : origins) {
		const uint64_t id = f.executor->submit("test_exec_write", args, origin, callable_mp(&f.probe, &ExecutorProbe::on_done));
		f.executor->poll(1000000);
		f.executor->resolve_approval(id, true, true);
	}
	const int approvals_before = f.probe.approval_calls;

	// Act
	f.executor->clear_session_grants("chat");
	f.executor->submit("test_exec_write", args, "mcp:session1", callable_mp(&f.probe, &ExecutorProbe::on_done));
	f.executor->poll(1000000);
	const int approvals_after_mcp = f.probe.approval_calls;
	f.executor->submit("test_exec_write", args, "chat", callable_mp(&f.probe, &ExecutorProbe::on_done));
	f.executor->poll(1000000);

	// Assert
	CHECK(approvals_before == 2);
	CHECK(approvals_after_mcp == 2); // Still granted for the MCP session.
	CHECK(f.probe.approval_calls == 3); // The chat must ask again.
	CHECK(String(f.probe.last_approval_info["origin"]) == "chat");
}

TEST_CASE("[AI][Executor] Unanswered approval times out with an error") {
	// Arrange
	ExecutorFixture f;
	f.executor->set_approval_timeout_usec(1000);
	f.submit_write();
	f.executor->poll(1000000);

	// Act
	OS::get_singleton()->delay_usec(5000);
	f.executor->poll(1000000);

	// Assert
	CHECK(f.probe.approval_calls == 1);
	CHECK(f.write_tool->runs == 0);
	CHECK(f.probe.done_calls == 1);
	CHECK(bool(f.probe.last_result["is_error"]));
	CHECK(String(f.probe.last_result["text"]).contains("timed out"));
}

TEST_CASE("[AI][Executor] Cancelled queued op finishes with an error and never runs") {
	// Arrange
	ExecutorFixture f;
	f.executor->set_approval_mode(AIApprovalMode::AUTO_EXCEPT_DESTRUCTIVE);
	const uint64_t id = f.submit_write();

	// Act
	f.executor->cancel(id);
	f.executor->poll(1000000);

	// Assert
	CHECK(f.write_tool->runs == 0);
	CHECK(f.probe.done_calls == 1);
	CHECK(bool(f.probe.last_result["is_error"]));
	CHECK(String(f.probe.last_result["text"]).contains("Cancel"));
}

TEST_CASE("[AI][Executor] Canceling an op that awaits approval finishes it with an error") {
	// Arrange
	ExecutorFixture f;
	const uint64_t id = f.submit_write();
	f.executor->poll(1000000);
	REQUIRE(f.probe.approval_calls == 1);

	// Act
	f.executor->cancel(id);
	f.executor->poll(1000000);

	// Assert
	CHECK(f.write_tool->runs == 0);
	CHECK(f.probe.done_calls == 1);
	CHECK(bool(f.probe.last_result["is_error"]));
}

TEST_CASE("[AI][Executor] Async tool finishes when its completion callable is called, once") {
	// Arrange
	ExecutorFixture f;
	Ref<DeferredAsyncTool> async_tool;
	async_tool.instantiate();
	async_tool->probe = &f.probe;
	f.registry->register_tool(async_tool);

	// Act
	f.executor->submit("test_exec_async", Dictionary(), "test", callable_mp(&f.probe, &ExecutorProbe::on_done));
	f.executor->poll(1000000);
	const int done_before = f.probe.done_calls;
	REQUIRE(f.probe.pending_done.is_valid());
	f.probe.pending_done.call(AIToolResult::ok("async done").to_dict());
	f.probe.pending_done.call(AIToolResult::ok("second call is ignored").to_dict());

	// Assert
	CHECK(done_before == 0);
	CHECK(f.probe.done_calls == 1);
	CHECK(String(f.probe.last_result["text"]) == "async done");
}

TEST_CASE("[AI][Executor] Canceling a running async op finishes it now and drops its late result") {
	// Arrange
	ExecutorFixture f;
	Ref<DeferredAsyncTool> async_tool;
	async_tool.instantiate();
	async_tool->probe = &f.probe;
	f.registry->register_tool(async_tool);
	const uint64_t id = f.executor->submit("test_exec_async", Dictionary(), "test", callable_mp(&f.probe, &ExecutorProbe::on_done));
	f.executor->poll(1000000);
	REQUIRE(f.probe.pending_done.is_valid());

	// Act
	f.executor->cancel(id);
	f.executor->poll(1000000);
	const int done_after_cancel = f.probe.done_calls;
	const String text_after_cancel = f.probe.last_result.get("text", String());
	f.probe.pending_done.call(AIToolResult::ok("late result").to_dict());

	// Assert
	CHECK(done_after_cancel == 1);
	CHECK(text_after_cancel == "Cancelled.");
	CHECK(f.probe.done_calls == 1);
	CHECK(String(f.probe.last_result["text"]) == "Cancelled.");
}

TEST_CASE("[AI][Executor] Missing required argument is rejected before asking for approval") {
	// Arrange
	ExecutorFixture f;

	// Act
	f.executor->submit("test_exec_write", Dictionary(), "test", callable_mp(&f.probe, &ExecutorProbe::on_done));
	f.executor->poll(1000000);

	// Assert
	CHECK(f.probe.approval_calls == 0);
	CHECK(f.write_tool->runs == 0);
	CHECK(f.probe.done_calls == 1);
	CHECK(bool(f.probe.last_result["is_error"]));
	CHECK(String(f.probe.last_result["text"]).contains("path"));
}

TEST_CASE("[AI][Executor] Answering an approval that already timed out is ignored quietly") {
	// Arrange
	ExecutorFixture f;
	f.executor->set_approval_timeout_usec(1000);
	const uint64_t id = f.submit_write();
	f.executor->poll(1000000);
	OS::get_singleton()->delay_usec(5000);
	f.executor->poll(1000000);

	// Act
	ERR_PRINT_OFF;
	f.executor->resolve_approval(id, true);
	ERR_PRINT_ON;

	// Assert
	CHECK(f.write_tool->runs == 0);
	CHECK(f.probe.done_calls == 1);
}

TEST_CASE("[AI][Executor] Zero budget poll still runs one queued op") {
	// Arrange
	ExecutorFixture f;
	f.executor->set_approval_mode(AIApprovalMode::AUTO_EXCEPT_DESTRUCTIVE);
	f.submit_write();

	// Act
	f.executor->poll(0);

	// Assert
	CHECK(f.write_tool->runs == 1);
	CHECK(f.probe.done_calls == 1);
}

TEST_CASE("[AI][Policy] Hand-written mode names map to the matching approval mode") {
	// Arrange
	const String spaced = " Ask Always ";
	const String dashed = "auto-except-destructive";

	// Act
	const AIApprovalMode from_spaced = AIApprovalPolicy::mode_from_string(spaced);
	const AIApprovalMode from_dashed = AIApprovalPolicy::mode_from_string(dashed);
	const AIApprovalMode from_unknown = AIApprovalPolicy::mode_from_string("bogus");

	// Assert
	CHECK(from_spaced == AIApprovalMode::ASK_ALWAYS);
	CHECK(from_dashed == AIApprovalMode::AUTO_EXCEPT_DESTRUCTIVE);
	CHECK(from_unknown == AIApprovalMode::AUTO_UNDOABLE);
}

} // namespace TestAIOpsExecutor
