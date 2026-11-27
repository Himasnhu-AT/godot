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

// Cancellation requests for ops that already left the queue (awaiting approval). Guarded by the executor's
// mutex; the executor is a singleton, so one set is enough. Kept here to leave the frozen header untouched.
static HashSet<uint64_t> pending_cancels;

// A grant answers one origin's request: the chat's "approve for session" must not approve MCP clients' calls,
// and one MCP session's grant must not carry over to another.
static String _grant_key(const String &p_origin, const String &p_tool) {
	return p_origin + "\n" + p_tool;
}

static bool _json_type_matches(const Variant &p_value, const String &p_type) {
	switch (p_value.get_type()) {
		case Variant::STRING:
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			return p_type == "string";
		case Variant::BOOL:
			return p_type == "boolean";
		case Variant::INT:
			return p_type == "integer" || p_type == "number";
		case Variant::FLOAT: {
			if (p_type == "number") {
				return true;
			}
			const double d = p_value;
			return p_type == "integer" && Math::is_equal_approx(d, Math::round(d));
		}
		case Variant::DICTIONARY:
			return p_type == "object";
		case Variant::ARRAY:
		case Variant::PACKED_STRING_ARRAY:
		case Variant::PACKED_INT32_ARRAY:
		case Variant::PACKED_INT64_ARRAY:
		case Variant::PACKED_FLOAT32_ARRAY:
		case Variant::PACKED_FLOAT64_ARRAY:
			return p_type == "array";
		default:
			return false;
	}
}

// Checks the arguments against the top level of the tool's JSON schema: required properties must be present
// and declared simple types must match. Returns an empty string when the arguments are acceptable.
static String _validate_args(const Dictionary &p_schema, const Dictionary &p_args) {
	Vector<String> problems;
	const Array required = p_schema.get("required", Array());
	for (const Variant &name : required) {
		if (!p_args.has(name) || p_args[name].get_type() == Variant::NIL) {
			problems.push_back("missing required argument '" + String(name) + "'");
		}
	}
	const Dictionary properties = p_schema.get("properties", Dictionary());
	for (const KeyValue<Variant, Variant> &E : p_args) {
		const Dictionary prop = properties.get(E.key, Dictionary());
		if (!prop.has("type") || E.value.get_type() == Variant::NIL) {
			continue; // Unknown or untyped property, or explicit null: the tool decides.
		}
		const Variant type = prop["type"];
		bool ok = false;
		if (type.get_type() == Variant::ARRAY) {
			for (const Variant &t : Array(type)) {
				ok = ok || _json_type_matches(E.value, t);
			}
		} else {
			ok = _json_type_matches(E.value, type);
		}
		if (!ok) {
			problems.push_back("argument '" + String(E.key) + "' must be of type " + String(Variant(type).stringify()));
		}
	}
	if (problems.is_empty()) {
		return String();
	}
	return "Invalid arguments: " + String("; ").join(problems) + ".";
}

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
	// Not queued: it may be awaiting approval or running asynchronously. `active` belongs to the main
	// thread, so poll() finishes it.
	pending_cancels.insert(p_id);
}

int AIOpsExecutor::get_queue_size() {
	MutexLock lock(mutex);
	return queue.size();
}

void AIOpsExecutor::poll(uint64_t p_budget_usec) {
	ERR_FAIL_COND(!Thread::is_main_thread());
	const uint64_t start = OS::get_singleton()->get_ticks_usec();

	// Cancel ops waiting for approval, and running async ops: the tool is not interrupted, but the caller gets
	// "Cancelled." now and the tool's late result is dropped by _finish().
	Vector<uint64_t> cancelled;
	{
		MutexLock lock(mutex);
		for (const uint64_t id : pending_cancels) {
			cancelled.push_back(id);
		}
		pending_cancels.clear();
	}
	for (const uint64_t id : cancelled) {
		const Op *op = active.getptr(id);
		if (op && (op->state == OP_AWAITING_APPROVAL || op->state == OP_RUNNING)) {
			_finish(id, AIToolResult::error("Cancelled."));
		}
	}

	// Time out stale approvals. A timeout of 0 disables it.
	Vector<uint64_t> timed_out;
	for (const KeyValue<uint64_t, Op> &E : active) {
		if (approval_timeout_usec > 0 && E.value.state == OP_AWAITING_APPROVAL && start - E.value.state_since_usec > approval_timeout_usec) {
			timed_out.push_back(E.key);
		}
	}
	for (uint64_t id : timed_out) {
		_finish(id, AIToolResult::error("Approval timed out: the user did not answer."));
	}

	// At least one op runs per poll, whatever the budget, so a tiny budget cannot starve the queue.
	bool first = true;
	while (first || OS::get_singleton()->get_ticks_usec() - start < p_budget_usec) {
		first = false;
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

	const String invalid = _validate_args(tool->get_input_schema(), p_op.args);
	if (!invalid.is_empty()) {
		_finish(p_op.id, AIToolResult::error(invalid));
		return;
	}

	AIApprovalDecision decision = AIApprovalPolicy::decide(approval_mode, tool->get_risk());
	if (decision == AIApprovalDecision::ASK && session_grants.has(_grant_key(p_op.context.origin, p_op.tool))) {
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
	// Copy before emitting: a listener may touch `active` and invalidate `op`.
	const Dictionary args = op->args;
	const AIToolContext context = op->context;
	Dictionary info;
	info["tool"] = op->tool;
	info["origin"] = op->context.origin;
	op = nullptr;
	emit_signal(SNAME("op_started"), p_id, info);
	if (!active.has(p_id)) {
		return; // Finished by a listener.
	}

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
	if (!op || op->state != OP_AWAITING_APPROVAL) {
		return; // Already answered, timed out or cancelled: the UI may answer late.
	}
	if (!p_approved) {
		_finish(p_id, AIToolResult::error("The user declined this tool call."));
		return;
	}
	if (p_remember_for_session) {
		session_grants.insert(_grant_key(op->context.origin, op->tool));
	}
	_run_op(p_id);
}

void AIOpsExecutor::clear_session_grants() {
	session_grants.clear();
}

void AIOpsExecutor::clear_session_grants(const String &p_origin) {
	const String prefix = p_origin + "\n";
	Vector<String> stale;
	for (const String &key : session_grants) {
		if (key.begins_with(prefix)) {
			stale.push_back(key);
		}
	}
	for (const String &key : stale) {
		session_grants.erase(key);
	}
}

AIOpsExecutor::AIOpsExecutor() {
	singleton = this;
}

AIOpsExecutor::~AIOpsExecutor() {
	if (singleton == this) {
		singleton = nullptr;
	}
	MutexLock lock(mutex);
	pending_cancels.clear();
}
