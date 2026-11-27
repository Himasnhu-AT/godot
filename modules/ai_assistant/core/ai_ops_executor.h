/**************************************************************************/
/*  ai_ops_executor.h                                                     */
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

// FROZEN CONTRACT (milestone 1). Implementation owned by W2.

#include "ai_tool.h"

#include "core/object/object.h"
#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/list.h"

// The single queue through which every tool call runs, whoever asked for it (the in-editor agent or an
// MCP client). submit() may be called from any thread; tools always run on the main thread inside poll().
class AIOpsExecutor : public Object {
	GDCLASS(AIOpsExecutor, Object);

public:
	enum OpState {
		OP_QUEUED,
		OP_AWAITING_APPROVAL,
		OP_RUNNING,
	};

private:
	struct Op {
		uint64_t id = 0;
		String tool;
		Dictionary args;
		AIToolContext context;
		Callable on_done; // Called on the main thread: on_done(op_id: int, result: Dictionary (AIToolResult::to_dict)).
		OpState state = OP_QUEUED;
		uint64_t state_since_usec = 0;
		bool cancelled = false;
	};

	static AIOpsExecutor *singleton;

	Mutex mutex;
	uint64_t next_id = 1;
	List<Op> queue; // OP_QUEUED, guarded by mutex.
	HashMap<uint64_t, Op> active; // OP_AWAITING_APPROVAL / OP_RUNNING, main thread only.
	HashSet<String> session_grants; // "<origin>\n<tool>" approved "for this session" by that origin only.
	AIApprovalMode approval_mode = AIApprovalMode::AUTO_UNDOABLE;
	uint64_t approval_timeout_usec = 120 * 1000000ULL;

	void _start_op(Op &p_op);
	void _run_op(uint64_t p_id);
	void _on_async_done(const Dictionary &p_result, uint64_t p_id);
	void _finish(uint64_t p_id, const AIToolResult &p_result);

protected:
	static void _bind_methods();

public:
	static AIOpsExecutor *get_singleton() { return singleton; }

	// Thread-safe. Returns the op id. p_on_done may be null.
	uint64_t submit(const String &p_tool, const Dictionary &p_args, const String &p_origin, const Callable &p_on_done = Callable());
	// Thread-safe. A queued op finishes with an error result; a running async op is not interrupted.
	void cancel(uint64_t p_id);
	// Main thread. Runs queued ops until p_budget_usec is spent, and times out stale approvals.
	void poll(uint64_t p_budget_usec = 10000);
	// Main thread. Answer to the approval_requested signal.
	void resolve_approval(uint64_t p_id, bool p_approved, bool p_remember_for_session = false);
	// Main thread. Without an origin, forgets every grant; with one ("chat", "mcp:<session>"), only that origin's.
	void clear_session_grants();
	void clear_session_grants(const String &p_origin);

	void set_approval_mode(AIApprovalMode p_mode) { approval_mode = p_mode; }
	AIApprovalMode get_approval_mode() const { return approval_mode; }
	void set_approval_timeout_usec(uint64_t p_usec) { approval_timeout_usec = p_usec; }
	int get_queue_size();

	// Signals:
	//   approval_requested(op_id: int, info: Dictionary { tool, args, risk, origin, description })
	//   op_started(op_id: int, info: Dictionary)
	//   op_finished(op_id: int, result: Dictionary)
	// If nothing is connected to approval_requested, calls that need approval are denied.

	AIOpsExecutor();
	~AIOpsExecutor();
};
