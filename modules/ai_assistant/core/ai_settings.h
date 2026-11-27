/**************************************************************************/
/*  ai_settings.h                                                         */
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

// FROZEN CONTRACT (milestone 1). Every editor setting of the module lives under "ai_assistant/".

#include "core/string/ustring.h"
#include "core/variant/variant.h"

#define AI_SETTING_DEFAULT_PROVIDER "ai_assistant/agent/default_provider"
#define AI_SETTING_APPROVAL_MODE "ai_assistant/agent/approval_mode"
#define AI_SETTING_MAX_TURNS "ai_assistant/agent/max_turns"
#define AI_SETTING_MAX_TOKENS "ai_assistant/agent/max_output_tokens"
#define AI_SETTING_EXTRA_INSTRUCTIONS "ai_assistant/agent/extra_instructions"
// Per provider: "ai_assistant/providers/<id>/model" and "ai_assistant/providers/<id>/base_url".
#define AI_SETTING_PROVIDERS_PREFIX "ai_assistant/providers/"
#define AI_SETTING_MCP_SERVER_ENABLED "ai_assistant/mcp_server/enabled"
#define AI_SETTING_MCP_SERVER_PORT "ai_assistant/mcp_server/port"
#define AI_SETTING_MCP_SERVER_ALLOWED_ORIGINS "ai_assistant/mcp_server/allowed_origins"
#define AI_SETTING_MCP_CLIENT_ENABLED "ai_assistant/mcp_client/enabled"
#define AI_SETTING_MCP_CLIENT_CONFIG_PATH "ai_assistant/mcp_client/config_path"
#define AI_SETTING_MCP_CLIENT_TRUST_READ_ONLY_HINTS "ai_assistant/mcp_client/trust_read_only_hints"

#define AI_MCP_DEFAULT_PORT 6570

// Wire formats a provider can speak.
#define AI_API_ANTHROPIC "anthropic" // Anthropic Messages API.
#define AI_API_OPENAI_RESPONSES "openai_responses" // OpenAI Responses API.
#define AI_API_OPENAI_CHAT "openai_chat" // OpenAI Chat Completions (and every compatible server).
#define AI_API_GEMINI "gemini" // Google Gemini generateContent.

struct AIProviderPreset {
	const char *id;
	const char *display_name;
	const char *api; // One of AI_API_*.
	const char *base_url;
	const char *default_model;
	const char *env_var; // API key environment variable, or "" when no key is needed.
};

// Built-in presets: anthropic, openai, gemini, kimi, openrouter, deepseek, ollama, custom.
const AIProviderPreset *ai_get_provider_presets(int *r_count);
const AIProviderPreset *ai_find_provider_preset(const String &p_id);
// False for providers that work without an API key: ollama (no key at all) and custom (local servers usually
// need none; a key from AI_CUSTOM_API_KEY or the settings is sent when there is one).
bool ai_provider_requires_key(const AIProviderPreset &p_preset);

// Module data directory (credentials, conversations, instance registry). Works in the editor and in
// headless/bridge mode. Created on demand.
String ai_get_data_dir();
// Tests only: redirect ai_get_data_dir() to a temporary directory. Empty restores the default.
void ai_set_data_dir_override(const String &p_dir);

// Reads one of the user's own "ai_assistant/*" editor settings. Always use this instead of EDITOR_GET or
// EditorSettings::get_setting(): those return the opened project's "editor_overrides/<name>" value first, and a
// project must not choose where API keys are sent, which commands start or what is approved. Project
// overrides of "ai_assistant/*" are ignored (with a warning, once per setting). Returns p_default when the
// editor settings are not available (tests, the --mcp-stdio bridge) or the setting does not exist.
Variant ai_get_setting(const String &p_name, const Variant &p_default = Variant());

// True when p_path is inside the opened project (res://, user://, or an absolute path under the project
// folder). Such files are controlled by the project, so they must not configure the module.
bool ai_is_project_path(const String &p_path);
// Same, for the project in p_project_dir (absolute path; empty: only res:// and user:// count).
bool ai_is_project_path_of(const String &p_path, const String &p_project_dir);

#ifdef TOOLS_ENABLED
class EditorSettings;
// ai_get_setting() on a given settings object instead of the singleton (tests).
Variant ai_get_setting_from(const EditorSettings *p_settings, const String &p_name, const Variant &p_default = Variant());

// Registers every "ai_assistant/*" editor setting with its default and hint. Called by the plugin.
void ai_register_editor_settings();
#endif
