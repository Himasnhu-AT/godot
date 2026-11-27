/**************************************************************************/
/*  ai_provider_factory.cpp                                               */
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

#include "../core/ai_credentials.h"
#include "../core/ai_settings.h"
#include "ai_provider.h"
#include "provider_anthropic.h"
#include "provider_gemini.h"
#include "provider_openai_chat.h"
#include "provider_openai_responses.h"

Ref<AIProvider> AIProviderFactory::create(const String &p_api) {
	if (p_api == AI_API_ANTHROPIC) {
		return memnew(AIProviderAnthropic);
	}
	if (p_api == AI_API_OPENAI_RESPONSES) {
		return memnew(AIProviderOpenAIResponses);
	}
	if (p_api == AI_API_OPENAI_CHAT) {
		return memnew(AIProviderOpenAIChat);
	}
	if (p_api == AI_API_GEMINI) {
		return memnew(AIProviderGemini);
	}
	return Ref<AIProvider>();
}

Ref<AIProvider> AIProviderFactory::create_from_settings(const String &p_provider_id, const String &p_model_override, String *r_error) {
	const AIProviderPreset *preset = ai_find_provider_preset(p_provider_id);
	if (!preset) {
		if (r_error) {
			*r_error = "Unknown AI provider: " + p_provider_id;
		}
		return Ref<AIProvider>();
	}
	AIProviderConfig cfg;
	cfg.id = preset->id;
	cfg.api = preset->api;
	cfg.base_url = preset->base_url;
	cfg.model = preset->default_model;
	// ai_get_setting(), not EDITOR_GET: a project must not redirect requests that carry the user's API key.
	const String prefix = String(AI_SETTING_PROVIDERS_PREFIX) + preset->id + "/";
	cfg.base_url = ai_get_setting(prefix + "base_url", cfg.base_url);
	cfg.model = ai_get_setting(prefix + "model", cfg.model);
	cfg.max_tokens = ai_get_setting(AI_SETTING_MAX_TOKENS, cfg.max_tokens);
	if (!p_model_override.is_empty()) {
		cfg.model = p_model_override;
	}
	cfg.api_key = AICredentials::get_api_key(p_provider_id);
	if (cfg.api_key.is_empty() && ai_provider_requires_key(*preset)) {
		if (r_error) {
			*r_error = vformat("No API key for %s. Set %s or add the key in the AI settings.", preset->display_name, preset->env_var);
		}
		return Ref<AIProvider>();
	}
	Ref<AIProvider> provider = create(cfg.api);
	if (provider.is_null()) {
		if (r_error) {
			*r_error = "Provider API not available yet: " + cfg.api;
		}
		return provider;
	}
	provider->configure(cfg);
	return provider;
}
