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

#include "core/io/dir_access.h"
#include "core/os/os.h"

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

static String data_dir_override;

void ai_set_data_dir_override(const String &p_dir) {
	data_dir_override = p_dir;
}

String ai_get_data_dir() {
	if (!data_dir_override.is_empty()) {
		if (!DirAccess::exists(data_dir_override)) {
			DirAccess::make_dir_recursive_absolute(data_dir_override);
		}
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
	return dir;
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
}
#endif
