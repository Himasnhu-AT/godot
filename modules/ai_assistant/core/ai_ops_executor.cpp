/**************************************************************************/
/*  ai_ops_executor.cpp                                                   */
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

#include "ai_ops_executor.h"

#include "ai_approval_policy.h"
#include "ai_tool_registry.h"

#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/os/thread.h"

AIOpsExecutor *AIOpsExecutor::singleton = nullptr;

void AIOpsExecutor::_bind_methods() {
	ADD_SIGNAL(MethodInfo("approval_requested", PropertyInfo(Variant::INT, "op_id"), PropertyInfo(Variant::DICTIONARY, "info")));
	ADD_SIGNAL(MethodInfo("op_started", PropertyInfo(Variant::INT, "op_id"), PropertyInfo(Variant::DICTIONARY, "info")));
	ADD_SIGNAL(MethodInfo("op_finished", PropertyInfo(Variant::INT, "op_id"), PropertyInfo(Variant::DICTIONARY, "result")));
}

uint64_t AIOpsExecutor::submit(const String &p_tool, const Dictionary &p_args, const String &p_origin, const Callable &p_on_done) {
	MutexLock lock(mutex);
	Op op;
	op.id = next_id++;
	op.tool = p_tool;
	op.args = p_args.duplicate(true);
	op.context.op_id = op.id;
	op.context.origin = p_origin;
	op.on_done = p_on_done;
	op.state = OP_QUEUED;
	op.state_since_usec = OS::get_singleton()->get_ticks_usec();
	queue.push_back(op);
	return op.id;
}

void AIOpsExecutor::cancel(uint64_t p_id) {
	MutexLock lock(mutex);
	for (Op &op : queue) {
		if (op.id == p_id) {
			op.cancelled = true; // Finished with an error by the next poll(), on the main thread.
			return;
		}
	}
}

int AIOpsExecutor::get_queue_size() {
	MutexLock lock(mutex);
	return queue.size();
}

void AIOpsExecutor::poll(uint64_t p_budget_usec) {
	ERR_FAIL_COND(!Thread::is_main_thread());
	const uint64_t start = OS::get_singleton()->get_ticks_usec();

	// Time out stale approvals.
	Vector<uint64_t> timed_out;
	for (const KeyValue<uint64_t, Op> &E : active) {
		if (E.value.state == OP_AWAITING_APPROVAL && start - E.value.state_since_usec > approval_timeout_usec) {
			timed_out.push_back(E.key);
		}
	}
	for (uint64_t id : timed_out) {
		_finish(id, AIToolResult::error("Approval timed out: the user did not answer."));
	}

	while (OS::get_singleton()->get_ticks_usec() - start < p_budget_usec) {
		Op op;
		{
			MutexLock lock(mutex);
			if (queue.is_empty()) {
				break;
			}
			op = queue.front()->get();
			queue.pop_front();
		}
		if (op.cancelled) {
			active[op.id] = op;
			_finish(op.id, AIToolResult::error("Cancelled."));
			continue;
		}
		_start_op(op);
	}
}

void AIOpsExecutor::_start_op(Op &p_op) {
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	Ref<AITool> tool = registry ? registry->get_tool(p_op.tool) : Ref<AITool>();
	active[p_op.id] = p_op;
	if (tool.is_null()) {
		_finish(p_op.id, AIToolResult::error("Unknown tool: '" + p_op.tool + "'."));
		return;
	}

	AIApprovalDecision decision = AIApprovalPolicy::decide(approval_mode, tool->get_risk());
	if (decision == AIApprovalDecision::ASK && session_grants.has(p_op.tool)) {
		decision = AIApprovalDecision::ALLOW;
	}
	if (decision == AIApprovalDecision::DENY) {
		_finish(p_op.id, AIToolResult::error("Denied by the approval policy."));
		return;
	}
	if (decision == AIApprovalDecision::ASK) {
		List<Connection> approval_listeners;
		get_signal_connection_list(SNAME("approval_requested"), &approval_listeners);
		if (approval_listeners.is_empty()) {
			_finish(p_op.id, AIToolResult::error("This tool needs the user's approval, and no approval UI is available."));
			return;
		}
		Op &op = active[p_op.id];
		op.state = OP_AWAITING_APPROVAL;
		op.state_since_usec = OS::get_singleton()->get_ticks_usec();
		Dictionary info;
		info["tool"] = op.tool;
		info["args"] = op.args;
		info["risk"] = ai_risk_to_string(tool->get_risk());
		info["origin"] = op.context.origin;
		info["description"] = tool->get_description();
		emit_signal(SNAME("approval_requested"), op.id, info);
		return;
	}
	_run_op(p_op.id);
}

void AIOpsExecutor::_run_op(uint64_t p_id) {
	Op *op = active.getptr(p_id);
	ERR_FAIL_NULL(op);
	Ref<AITool> tool = AIToolRegistry::get_singleton()->get_tool(op->tool);
	if (tool.is_null()) {
		_finish(p_id, AIToolResult::error("Tool was removed: '" + op->tool + "'."));
		return;
	}
	op->state = OP_RUNNING;
	op->state_since_usec = OS::get_singleton()->get_ticks_usec();
	Dictionary info;
	info["tool"] = op->tool;
	info["origin"] = op->context.origin;
	emit_signal(SNAME("op_started"), p_id, info);

	const Dictionary args = op->args;
	const AIToolContext context = op->context;
	if (tool->is_async()) {
		tool->execute_async(args, context, callable_mp(this, &AIOpsExecutor::_on_async_done).bind(p_id));
	} else {
		_finish(p_id, tool->execute(args, context));
	}
}

void AIOpsExecutor::_on_async_done(const Dictionary &p_result, uint64_t p_id) {
	if (!Thread::is_main_thread()) {
		callable_mp(this, &AIOpsExecutor::_on_async_done).call_deferred(p_result, p_id);
		return;
	}
	_finish(p_id, AIToolResult::from_dict(p_result));
}

void AIOpsExecutor::_finish(uint64_t p_id, const AIToolResult &p_result) {
	Op *op = active.getptr(p_id);
	if (!op) {
		return; // Already finished (e.g. cancelled, then completed).
	}
	const Callable on_done = op->on_done;
	active.erase(p_id);
	const Dictionary result = p_result.to_dict();
	emit_signal(SNAME("op_finished"), p_id, result);
	if (on_done.is_valid()) {
		on_done.call(p_id, result);
	}
}

void AIOpsExecutor::resolve_approval(uint64_t p_id, bool p_approved, bool p_remember_for_session) {
	ERR_FAIL_COND(!Thread::is_main_thread());
	Op *op = active.getptr(p_id);
	ERR_FAIL_NULL(op);
	ERR_FAIL_COND(op->state != OP_AWAITING_APPROVAL);
	if (!p_approved) {
		_finish(p_id, AIToolResult::error("The user declined this tool call."));
		return;
	}
	if (p_remember_for_session) {
		session_grants.insert(op->tool);
	}
	_run_op(p_id);
}

void AIOpsExecutor::clear_session_grants() {
	session_grants.clear();
}

AIOpsExecutor::AIOpsExecutor() {
	singleton = this;
}

AIOpsExecutor::~AIOpsExecutor() {
	if (singleton == this) {
		singleton = nullptr;
	}
}
