/**************************************************************************/
/*  ai_assistant_plugin.cpp                                               */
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

#include "ai_assistant_plugin.h"

#include "../core/ai_approval_policy.h"
#include "../core/ai_ops_executor.h"
#include "../core/ai_settings.h"
#include "../core/ai_tool_registry.h"
#include "../core/tools/ai_echo_tool.h"
#include "../mcp/mcp_client_manager.h"
#include "../mcp/mcp_server.h"
#include "ai_chat_dock.h"
#include "ai_game_debugger_plugin.h"
#include "tools/ai_editor_tools.h"

#include "core/config/engine.h"
#include "editor/editor_log.h"
#include "editor/editor_node.h"
#include "editor/settings/editor_settings.h"

void AIAssistantPlugin::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_INTERNAL_PROCESS: {
			if (!started) {
				if (EditorNode::get_singleton()->is_editor_ready()) {
					_start();
				}
				return;
			}
			if (AIOpsExecutor::get_singleton()) {
				AIOpsExecutor::get_singleton()->poll(10000);
			}
			if (mcp_server && mcp_server->is_running()) {
				mcp_server->poll(10000);
			}
			if (mcp_clients) {
				mcp_clients->poll();
			}
			ai_game_debugger_poll();
		} break;

		case EditorSettings::NOTIFICATION_EDITOR_SETTINGS_CHANGED: {
			if (started && EditorSettings::get_singleton()->check_changed_settings_in_group("ai_assistant")) {
				_apply_settings();
			}
			if (started && mcp_clients && EditorSettings::get_singleton()->check_changed_settings_in_group("ai_assistant/mcp_client")) {
				if (bool(ai_get_setting(AI_SETTING_MCP_CLIENT_ENABLED, false)) && !Engine::get_singleton()->is_recovery_mode_hint()) {
					mcp_clients->reload();
				} else {
					mcp_clients->stop_all();
				}
			}
		} break;

		case NOTIFICATION_EXIT_TREE: {
			_stop();
		} break;
	}
}

void AIAssistantPlugin::_start() {
	started = true;
	AIToolRegistry::get_singleton()->register_tool(memnew(AIEchoTool));
	ai_register_editor_tools();
	ai_game_debugger_start(this);
	_apply_settings();
	if (Engine::get_singleton()->is_recovery_mode_hint()) {
		// Recovery mode runs no project or external code: no MCP server (external agents could run the
		// game) and no MCP client servers (commands started on open).
		EditorNode::get_log()->add_message("--- AI Assistant: MCP server and MCP clients are disabled in recovery mode ---", EditorLog::MSG_TYPE_EDITOR);
		return;
	}
	if (mcp_clients && bool(ai_get_setting(AI_SETTING_MCP_CLIENT_ENABLED, false))) {
		mcp_clients->reload();
	}
}

void AIAssistantPlugin::_stop() {
	if (!started) {
		return;
	}
	started = false;
	if (mcp_server) {
		mcp_server->stop();
	}
	if (mcp_clients) {
		mcp_clients->stop_all();
	}
	ai_game_debugger_stop(this);
	ai_unregister_editor_tools();
	if (AIToolRegistry::get_singleton()) {
		AIToolRegistry::get_singleton()->unregister_tool("echo");
	}
}

void AIAssistantPlugin::_apply_settings() {
	AIOpsExecutor::get_singleton()->set_approval_mode(AIApprovalPolicy::mode_from_string(ai_get_setting(AI_SETTING_APPROVAL_MODE, "auto_undoable")));
	_update_mcp_server();
}

void AIAssistantPlugin::_update_mcp_server() {
	if (!mcp_server) {
		return;
	}
	const bool want = !Engine::get_singleton()->is_recovery_mode_hint() && (MCPServer::port_override > 0 || bool(ai_get_setting(AI_SETTING_MCP_SERVER_ENABLED, false)));
	const int port = MCPServer::port_override > 0 ? MCPServer::port_override : int(ai_get_setting(AI_SETTING_MCP_SERVER_PORT, AI_MCP_DEFAULT_PORT));
	if (mcp_server->is_running() && (!want || mcp_server->get_port() != port)) {
		mcp_server->stop();
		EditorNode::get_log()->add_message("--- MCP server stopped ---", EditorLog::MSG_TYPE_EDITOR);
	}
	if (want && !mcp_server->is_running()) {
		const Error err = mcp_server->start(port);
		if (err == OK) {
			EditorNode::get_log()->add_message("--- MCP server listening on " + mcp_server->get_url() + " ---", EditorLog::MSG_TYPE_EDITOR);
		} else {
			EditorNode::get_log()->add_message("--- Failed to start MCP server on port " + itos(port) + ": " + error_names[err] + " ---", EditorLog::MSG_TYPE_EDITOR);
		}
	}
}

AIAssistantPlugin::AIAssistantPlugin() {
	ai_register_editor_settings();
	mcp_server = memnew(MCPServer);
	mcp_clients = memnew(MCPClientManager);
	dock = memnew(AIChatDock);
	add_dock(dock);
	set_process_internal(true);
}

AIAssistantPlugin::~AIAssistantPlugin() {
	_stop();
	if (mcp_clients) {
		memdelete(mcp_clients);
	}
	if (mcp_server) {
		memdelete(mcp_server);
	}
}
