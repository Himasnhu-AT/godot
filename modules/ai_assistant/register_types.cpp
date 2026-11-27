/**************************************************************************/
/*  register_types.cpp                                                    */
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

#include "register_types.h"

#include "mcp/mcp_client.h"
#include "mcp/mcp_stdio_bridge.h"
#include "runtime/ai_game_bridge.h"
#include "runtime/ai_verify_runner.h"

#include "core/ai_ops_executor.h"
#include "core/ai_tool_registry.h"
#include "core/object/class_db.h"

#ifdef TOOLS_ENABLED
#include "editor/ai_assistant_plugin.h"
#include "editor/plugins/editor_plugin.h"
#endif // TOOLS_ENABLED

static AIToolRegistry *tool_registry = nullptr;
static AIOpsExecutor *ops_executor = nullptr;

void initialize_ai_assistant_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		// AITool, AIToolRegistry and AIOpsExecutor are GDCLASS objects but are not registered with
		// ClassDB: they are internal to the module, like most editor docks. Only classes that must be
		// found by name are registered, as internal classes, so no XML docs are needed.
		// MainLoop behind `--mcp-stdio`; main.cpp instantiates it directly. (Internal classes can't be
		// created by name, so `--main-loop MCPStdioBridge` does not work; use `--mcp-stdio`.)
		GDREGISTER_INTERNAL_CLASS(MCPStdioBridge);

		tool_registry = memnew(AIToolRegistry);
		ops_executor = memnew(AIOpsExecutor);

		// Inside a game started from the editor (remote debugger active): answers the game_* tools.
		AIGameBridge::initialize();
	}
#ifdef TOOLS_ENABLED
	else if (p_level == MODULE_INITIALIZATION_LEVEL_EDITOR) {
		EditorPlugins::add_by_type<AIAssistantPlugin>();
	}
#endif // TOOLS_ENABLED
}

void uninitialize_ai_assistant_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		// Writes the --ai-verify fallback results.json (if the probe left none) once the game has shut down.
		AIVerifyRunner::shutdown();
		// Stdio MCP servers stop in the background after their client closes; wait for the last ones.
		MCPStdioTransport::finish_shutdowns();
		AIGameBridge::finalize();
		if (ops_executor) {
			memdelete(ops_executor);
			ops_executor = nullptr;
		}
		if (tool_registry) {
			memdelete(tool_registry);
			tool_registry = nullptr;
		}
	}
}
