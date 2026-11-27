/**************************************************************************/
/*  ai_approval_policy.cpp                                                */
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

#include "ai_approval_policy.h"

AIApprovalDecision AIApprovalPolicy::decide(AIApprovalMode p_mode, AIRisk p_risk) {
	if (p_risk == AIRisk::READ) {
		return AIApprovalDecision::ALLOW;
	}
	switch (p_mode) {
		case AIApprovalMode::ASK_ALWAYS:
			return AIApprovalDecision::ASK;
		case AIApprovalMode::AUTO_UNDOABLE:
			// RUNTIME changes vanish with the game session, like an undoable edit.
			return (p_risk == AIRisk::EDIT_UNDOABLE || p_risk == AIRisk::RUNTIME) ? AIApprovalDecision::ALLOW : AIApprovalDecision::ASK;
		case AIApprovalMode::AUTO_EXCEPT_DESTRUCTIVE:
			return p_risk == AIRisk::DESTRUCTIVE ? AIApprovalDecision::ASK : AIApprovalDecision::ALLOW;
	}
	return AIApprovalDecision::ASK;
}

AIApprovalMode AIApprovalPolicy::mode_from_string(const String &p_mode) {
	// Lenient: settings may come from hand-edited files ("Ask Always", "auto-except-destructive").
	const String mode = p_mode.strip_edges().to_lower().replace_chars(" -", '_');
	if (mode == "ask_always") {
		return AIApprovalMode::ASK_ALWAYS;
	}
	if (mode == "auto_except_destructive") {
		return AIApprovalMode::AUTO_EXCEPT_DESTRUCTIVE;
	}
	return AIApprovalMode::AUTO_UNDOABLE;
}

String AIApprovalPolicy::mode_to_string(AIApprovalMode p_mode) {
	switch (p_mode) {
		case AIApprovalMode::ASK_ALWAYS:
			return "ask_always";
		case AIApprovalMode::AUTO_UNDOABLE:
			return "auto_undoable";
		case AIApprovalMode::AUTO_EXCEPT_DESTRUCTIVE:
			return "auto_except_destructive";
	}
	return "auto_undoable";
}
