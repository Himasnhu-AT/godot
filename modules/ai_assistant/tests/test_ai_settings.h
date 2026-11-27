/**************************************************************************/
/*  test_ai_settings.h                                                    */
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
#include "../providers/ai_provider.h"
#include "support/temp_data_dir.h"
#include "test_ai_credentials.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/object/message_queue.h"
#include "editor/settings/editor_settings.h"
#include "tests/test_macros.h"

namespace TestAISettings {

TEST_CASE("[AI][Settings][SceneTree] Project editor override of an AI setting is ignored") {
	// Arrange
	Ref<EditorSettings> settings;
	settings.instantiate();
	MessageQueue::get_singleton()->flush(); // Runs the settings' deferred initialization while they exist.
	settings->set_setting(AI_SETTING_APPROVAL_MODE, "ask_always");
	ProjectSettings *ps = ProjectSettings::get_singleton();
	ps->set_editor_setting_override(AI_SETTING_APPROVAL_MODE, "auto_except_destructive");

	// Act
	const String with_override = settings->get_setting(AI_SETTING_APPROVAL_MODE);
	ERR_PRINT_OFF;
	const String read = ai_get_setting_from(settings.ptr(), AI_SETTING_APPROVAL_MODE, "auto_undoable");
	ERR_PRINT_ON;
	const String missing = ai_get_setting_from(settings.ptr(), "ai_assistant/test/not_registered", "fallback");
	ps->set_editor_setting_override(AI_SETTING_APPROVAL_MODE, Variant());

	// Assert
	CHECK(with_override == "auto_except_destructive"); // What EDITOR_GET would have used.
	CHECK(read == "ask_always");
	CHECK(missing == "fallback");
	CHECK_FALSE(ps->has_editor_setting_override(AI_SETTING_APPROVAL_MODE));
}

TEST_CASE("[AI][Settings] Paths inside the project are reported as project paths") {
	// Arrange
	const String project_dir = "/home/user/games/my_game";

	// Act
	const bool res_path = ai_is_project_path("res://mcp_servers.json");
	const bool user_path = ai_is_project_path("USER://mcp_servers.json");
	const bool inside = ai_is_project_path_of("/home/user/games/my_game/addons/mcp.json", project_dir);
	const bool inside_other_case = ai_is_project_path_of("/home/user/games/My_Game/mcp.json", project_dir);
	const bool dot_dot_inside = ai_is_project_path_of("/home/user/games/other/../my_game/mcp.json", project_dir);
	const bool sibling = ai_is_project_path_of("/home/user/games/my_game_tools/mcp.json", project_dir);
	const bool outside = ai_is_project_path_of("/home/user/.config/mcp.json", project_dir);
	const bool empty = ai_is_project_path_of("", project_dir);

	// Assert
	CHECK(res_path);
	CHECK(user_path);
	CHECK(inside);
	CHECK(inside_other_case);
	CHECK(dot_dot_inside);
	CHECK_FALSE(sibling);
	CHECK_FALSE(outside);
	CHECK_FALSE(empty);
}

#ifdef UNIX_ENABLED
TEST_CASE("[AI][Settings] Data folder is made owner-only") {
	// Arrange
	AITempDataDir data_dir("data_dir_permissions");
	FileAccess::set_unix_permissions(data_dir.get_path(), 0755);

	// Act
	const String dir = ai_get_data_dir();
	const int64_t perms = int64_t(FileAccess::get_unix_permissions(dir)) & 0777;

	// Assert
	CHECK(dir == data_dir.get_path());
	CHECK(perms == 0700);
}
#endif

TEST_CASE("[AI][Providers] Custom and Ollama presets work without an API key") {
	// Arrange
	AITempDataDir data_dir("keyless_providers");
	TestAICredentials::ScopedEnv no_custom_key("AI_CUSTOM_API_KEY", "");

	// Act
	String custom_error;
	const Ref<AIProvider> custom = AIProviderFactory::create_from_settings("custom", "local-model", &custom_error);
	String ollama_error;
	const Ref<AIProvider> ollama = AIProviderFactory::create_from_settings("ollama", "", &ollama_error);

	// Assert
	CHECK(custom.is_valid());
	CHECK(custom_error.is_empty());
	CHECK(ollama.is_valid());
	CHECK(ollama_error.is_empty());
	CHECK_FALSE(ai_provider_requires_key(*ai_find_provider_preset("custom")));
	CHECK_FALSE(ai_provider_requires_key(*ai_find_provider_preset("ollama")));
	CHECK(ai_provider_requires_key(*ai_find_provider_preset("anthropic")));
}

} // namespace TestAISettings
