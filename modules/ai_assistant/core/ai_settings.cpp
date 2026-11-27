/**************************************************************************/
/*  ai_settings.cpp                                                       */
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

#include "ai_settings.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/templates/hash_set.h"

#ifdef TOOLS_ENABLED
#include "editor/file_system/editor_paths.h"
#include "editor/settings/editor_settings.h"
#endif

// Default model ids are only defaults: users pick any model in the dock or the settings.
static const AIProviderPreset provider_presets[] = {
	{ "anthropic", "Anthropic (Claude)", AI_API_ANTHROPIC, "https://api.anthropic.com", "claude-sonnet-5-5", "ANTHROPIC_API_KEY" },
	{ "openai", "OpenAI", AI_API_OPENAI_RESPONSES, "https://api.openai.com/v1", "gpt-6.2-astra", "OPENAI_API_KEY" },
	{ "gemini", "Google Gemini", AI_API_GEMINI, "https://generativelanguage.googleapis.com/v1beta", "gemini-4-carbon", "GEMINI_API_KEY" },
	{ "kimi", "Moonshot Kimi", AI_API_OPENAI_CHAT, "https://api.moonshot.ai/v1", "kimi-k3.1-pro", "MOONSHOT_API_KEY" },
	{ "openrouter", "OpenRouter", AI_API_OPENAI_CHAT, "https://openrouter.ai/api/v1", "anthropic/claude-sonnet-5.5", "OPENROUTER_API_KEY" },
	{ "deepseek", "DeepSeek", AI_API_OPENAI_CHAT, "https://api.deepseek.com", "deepseek-v4-pro", "DEEPSEEK_API_KEY" },
	{ "ollama", "Ollama (local)", AI_API_OPENAI_CHAT, "http://127.0.0.1:11434/v1", "qwen3.8", "" },
	{ "custom", "Custom (OpenAI-compatible)", AI_API_OPENAI_CHAT, "http://127.0.0.1:8080/v1", "", "AI_CUSTOM_API_KEY" },
};

const AIProviderPreset *ai_get_provider_presets(int *r_count) {
	*r_count = sizeof(provider_presets) / sizeof(provider_presets[0]);
	return provider_presets;
}

const AIProviderPreset *ai_find_provider_preset(const String &p_id) {
	for (const AIProviderPreset &preset : provider_presets) {
		if (p_id == preset.id) {
			return &preset;
		}
	}
	return nullptr;
}

bool ai_provider_requires_key(const AIProviderPreset &p_preset) {
	return p_preset.env_var[0] != 0 && String(p_preset.id) != "custom";
}

static String data_dir_override;

// The folder holds API keys, the MCP token and conversations: only the owner may enter it.
static void _restrict_dir(const String &p_dir) {
	const BitField<FileAccess::UnixPermissionFlags> owner_rwx = FileAccess::UNIX_READ_OWNER | FileAccess::UNIX_WRITE_OWNER | FileAccess::UNIX_EXECUTE_OWNER;
	if ((int64_t(FileAccess::get_unix_permissions(p_dir)) & 0777) != int64_t(owner_rwx)) {
		FileAccess::set_unix_permissions(p_dir, owner_rwx);
	}
}

void ai_set_data_dir_override(const String &p_dir) {
	data_dir_override = p_dir;
}

String ai_get_data_dir() {
	if (!data_dir_override.is_empty()) {
		if (!DirAccess::exists(data_dir_override)) {
			DirAccess::make_dir_recursive_absolute(data_dir_override);
		}
		_restrict_dir(data_dir_override);
		return data_dir_override;
	}
	String base;
#ifdef TOOLS_ENABLED
	if (EditorPaths::get_singleton()) {
		base = EditorPaths::get_singleton()->get_data_dir();
	}
#endif
	if (base.is_empty()) {
		base = OS::get_singleton()->get_data_path().path_join(OS::get_singleton()->get_godot_dir_name());
	}
	const String dir = base.path_join("ai_assistant");
	if (!DirAccess::exists(dir)) {
		DirAccess::make_dir_recursive_absolute(dir);
	}
	_restrict_dir(dir);
	return dir;
}

bool ai_is_project_path(const String &p_path) {
	return ai_is_project_path_of(p_path, ProjectSettings::get_singleton() ? ProjectSettings::get_singleton()->get_resource_path() : String());
}

bool ai_is_project_path_of(const String &p_path, const String &p_project_dir) {
	const String path = p_path.strip_edges();
	if (path.is_empty()) {
		return false;
	}
	const String lower = path.to_lower();
	if (lower.begins_with("res://") || lower.begins_with("user://")) {
		return true;
	}
	const String project_dir = p_project_dir.strip_edges();
	if (project_dir.is_empty()) {
		return false;
	}
	// Compare case-insensitively: on macOS and Windows "/Proj" and "/proj" are the same folder.
	const String abs = path.simplify_path().to_lower();
	const String root = project_dir.simplify_path().to_lower().trim_suffix("/");
	if (root.is_empty()) {
		return false;
	}
	return abs == root || abs.begins_with(root + "/");
}

#ifdef TOOLS_ENABLED
static Mutex override_warning_mutex;
static HashSet<String> override_warned;

Variant ai_get_setting_from(const EditorSettings *p_settings, const String &p_name, const Variant &p_default) {
	if (!p_settings || !p_settings->has_setting(p_name)) {
		return p_default;
	}
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (ps && ps->has_editor_setting_override(p_name)) {
		MutexLock lock(override_warning_mutex);
		if (!override_warned.has(p_name)) {
			override_warned.insert(p_name);
			WARN_PRINT(vformat("The project overrides the editor setting \"%s\" (editor_overrides in project.godot). AI Assistant settings can't be overridden by a project: the override is ignored.", p_name));
		}
	}
	// Object::get() reads the user's own value; EditorSettings::get_setting() would return the project override.
	bool valid = false;
	const Variant value = p_settings->get(p_name, &valid);
	return valid ? value : p_default;
}
#endif

Variant ai_get_setting(const String &p_name, const Variant &p_default) {
#ifdef TOOLS_ENABLED
	return ai_get_setting_from(EditorSettings::get_singleton(), p_name, p_default);
#else
	return p_default;
#endif
}

#ifdef TOOLS_ENABLED
void ai_register_editor_settings() {
	EditorSettings *es = EditorSettings::get_singleton();
	ERR_FAIL_NULL(es);

	String provider_ids;
	for (const AIProviderPreset &preset : provider_presets) {
		provider_ids += String(provider_ids.is_empty() ? "" : ",") + preset.id;
	}

	EDITOR_DEF_BASIC(AI_SETTING_DEFAULT_PROVIDER, "anthropic");
	es->add_property_hint(PropertyInfo(Variant::STRING, AI_SETTING_DEFAULT_PROVIDER, PROPERTY_HINT_ENUM_SUGGESTION, provider_ids));
	EDITOR_DEF_BASIC(AI_SETTING_APPROVAL_MODE, "auto_undoable");
	es->add_property_hint(PropertyInfo(Variant::STRING, AI_SETTING_APPROVAL_MODE, PROPERTY_HINT_ENUM, "ask_always,auto_undoable,auto_except_destructive"));
	EDITOR_DEF(AI_SETTING_MAX_TURNS, 25);
	es->add_property_hint(PropertyInfo(Variant::INT, AI_SETTING_MAX_TURNS, PROPERTY_HINT_RANGE, "1,200,1"));
	EDITOR_DEF(AI_SETTING_MAX_TOKENS, 8192);
	es->add_property_hint(PropertyInfo(Variant::INT, AI_SETTING_MAX_TOKENS, PROPERTY_HINT_RANGE, "256,200000,1"));
	EDITOR_DEF(AI_SETTING_EXTRA_INSTRUCTIONS, "");
	es->add_property_hint(PropertyInfo(Variant::STRING, AI_SETTING_EXTRA_INSTRUCTIONS, PROPERTY_HINT_MULTILINE_TEXT));

	for (const AIProviderPreset &preset : provider_presets) {
		const String prefix = String(AI_SETTING_PROVIDERS_PREFIX) + preset.id + "/";
		EDITOR_DEF(prefix + "model", preset.default_model);
		EDITOR_DEF(prefix + "base_url", preset.base_url);
	}

	EDITOR_DEF_BASIC(AI_SETTING_MCP_SERVER_ENABLED, false);
	EDITOR_DEF(AI_SETTING_MCP_SERVER_PORT, AI_MCP_DEFAULT_PORT);
	es->add_property_hint(PropertyInfo(Variant::INT, AI_SETTING_MCP_SERVER_PORT, PROPERTY_HINT_RANGE, "1024,65535,1"));
	EDITOR_DEF(AI_SETTING_MCP_SERVER_ALLOWED_ORIGINS, "");
	EDITOR_DEF(AI_SETTING_MCP_CLIENT_ENABLED, true);
	EDITOR_DEF(AI_SETTING_MCP_CLIENT_CONFIG_PATH, "");
	es->add_property_hint(PropertyInfo(Variant::STRING, AI_SETTING_MCP_CLIENT_CONFIG_PATH, PROPERTY_HINT_GLOBAL_FILE, "*.json"));
	EDITOR_DEF(AI_SETTING_MCP_CLIENT_TRUST_READ_ONLY_HINTS, false);
}
#endif
