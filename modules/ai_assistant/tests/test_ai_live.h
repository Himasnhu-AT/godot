/**************************************************************************/
/*  test_ai_live.h                                                        */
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

// Live connectivity tests: real HTTPS requests to real model providers. Every case skips (with a message)
// when its credentials are missing, so CI without secrets stays green. Run them on purpose with:
//   bin/godot.macos.editor.dev.arm64 --test --test-case="*[AI][Live]*"
// Exclude them from a normal run with --test-case-exclude="*[Live]*".

#include "../agent/ai_agent_session.h"
#include "../agent/ai_conversation.h"
#include "../core/ai_ops_executor.h"
#include "../core/ai_settings.h"
#include "../core/ai_tool_registry.h"
#include "../core/tools/ai_echo_tool.h"
#include "../providers/ai_provider.h"
#include "support/live_tls.h"
#include "support/temp_data_dir.h"

#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "tests/test_macros.h"

namespace TestAILive {

static const char *OPENROUTER_BASE = "https://openrouter.ai/api/v1";

struct LiveAgentLog : public Object {
	String text;
	Vector<Dictionary> tools_finished;
	Vector<String> errors;
	String finished_reason;
	void on_text(const String &p_text) { text += p_text; }
	void on_tool_finished(const Dictionary &p_info) { tools_finished.push_back(p_info); }
	void on_error(const String &p_message) { errors.push_back(p_message); }
	void on_finished(const String &p_reason) { finished_reason = p_reason; }
};

// Runs the real agent loop: provider request -> echo tool call -> executor -> tool result sent back -> final
// answer. This checks the request history round-trip (tool_use + tool_result), not just the first response.
static Ref<AIProvider> make_provider(const String &p_api, const String &p_base_url, const String &p_model, const String &p_key) {
	Ref<AIProvider> provider = AIProviderFactory::create(p_api);
	if (provider.is_valid()) {
		AIProviderConfig cfg;
		cfg.id = "live";
		cfg.api = p_api;
		cfg.base_url = p_base_url;
		cfg.model = p_model;
		cfg.api_key = p_key;
		cfg.max_tokens = 400; // Enough for a tool call and a short answer; keeps live runs cheap.
		provider->configure(cfg);
	}
	return provider;
}

// Builds the provider exactly like the chat dock: preset + settings + AICredentials (environment first).
static Ref<AIProvider> make_preset_provider(const String &p_preset_id, const String &p_model = String()) {
	String error;
	Ref<AIProvider> provider = AIProviderFactory::create_from_settings(p_preset_id, p_model, &error);
	INFO("create_from_settings error: ", error);
	CHECK(provider.is_valid());
	return provider;
}

static void run_live_agent(const Ref<AIProvider> &p_provider) {
	// Arrange
	if (p_provider.is_null()) {
		return;
	}
	ai_live_ensure_tls_certificates();
	AITempDataDir data_dir("live_agent");
	AIToolRegistry *registry = AIToolRegistry::get_singleton();
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	CHECK(registry != nullptr);
	CHECK(executor != nullptr);
	if (!registry || !executor) {
		return;
	}
	registry->register_tool(memnew(AIEchoTool));
	const String model = p_provider->get_config().model;

	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(p_provider);
	session->set_include_remote_tools(false);
	session->set_max_turns(4);
	session->set_system_prompt("You are a connectivity test. Follow the user's instructions exactly and keep answers short.");
	LiveAgentLog log;
	session->connect("text_delta", callable_mp(&log, &LiveAgentLog::on_text));
	session->connect("tool_finished", callable_mp(&log, &LiveAgentLog::on_tool_finished));
	session->connect("error", callable_mp(&log, &LiveAgentLog::on_error));
	session->connect("finished", callable_mp(&log, &LiveAgentLog::on_finished));

	// Act
	CHECK(session->send_user_message("Call the echo tool with text \"godot-live-7319\". After you get the result, reply with exactly the text the tool returned.") == OK);
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + 180000;
	while (session->is_running() && OS::get_singleton()->get_ticks_msec() < deadline) {
		session->process();
		executor->poll(100000);
		OS::get_singleton()->delay_usec(5000);
	}
	const bool timed_out = session->is_running();
	if (timed_out) {
		session->stop();
	}
	registry->unregister_tool("echo");

	// Assert
	String errors;
	for (const String &e : log.errors) {
		errors += e + "\n";
	}
	INFO("model: ", model, " | errors: ", errors, " | final text: ", log.text.right(300), " | finished: ", log.finished_reason);
	CHECK_FALSE(timed_out);
	CHECK(log.errors.is_empty());
	CHECK(log.tools_finished.size() >= 1);
	if (log.tools_finished.is_empty()) {
		return; // REQUIRE would abort the whole test binary (no exceptions); CHECK already failed.
	}
	const Dictionary first = log.tools_finished[0];
	CHECK(String(first.get("name", "")) == "echo");
	const Dictionary result = first.get("result", Dictionary());
	CHECK_FALSE(bool(result.get("is_error", true)));
	CHECK(String(result.get("text", "")).contains("godot-live-7319"));
	CHECK(log.text.contains("godot-live-7319"));
	CHECK(session->get_turn_count() >= 2);
}

static String live_env(const char *p_name) {
	return OS::get_singleton()->get_environment(p_name);
}

#define AI_LIVE_OPENROUTER_CASE(m_name, m_model) \
	TEST_CASE("[AI][Live] OpenRouter " m_name " completes a tool round-trip through the agent") { \
		const String key = live_env("OPENROUTER_API_KEY"); \
		if (key.is_empty()) { \
			MESSAGE("OPENROUTER_API_KEY not set: skipped."); \
			return; \
		} \
		run_live_agent(make_provider(AI_API_OPENAI_CHAT, OPENROUTER_BASE, m_model, key)); \
	}

AI_LIVE_OPENROUTER_CASE("Claude", "anthropic/claude-haiku-5.5")
AI_LIVE_OPENROUTER_CASE("GPT", "openai/gpt-6-luna")
AI_LIVE_OPENROUTER_CASE("Gemini", "google/gemini-3.8-flash")
AI_LIVE_OPENROUTER_CASE("Kimi", "moonshotai/kimi-k3.1-pro")
AI_LIVE_OPENROUTER_CASE("DeepSeek", "deepseek/deepseek-v4.1-flash")

#undef AI_LIVE_OPENROUTER_CASE

TEST_CASE("[AI][Live] OpenRouter Responses API completes a tool round-trip through the agent") {
	const String key = live_env("OPENROUTER_API_KEY");
	if (key.is_empty()) {
		MESSAGE("OPENROUTER_API_KEY not set: skipped.");
		return;
	}
	run_live_agent(make_provider(AI_API_OPENAI_RESPONSES, OPENROUTER_BASE, "openai/gpt-6-luna", key));
}

TEST_CASE("[AI][Live] Anthropic Messages API completes a tool round-trip through the agent") {
	const String key = live_env("ANTHROPIC_API_KEY");
	if (key.is_empty()) {
		MESSAGE("ANTHROPIC_API_KEY not set: skipped.");
		return;
	}
	run_live_agent(make_preset_provider("anthropic"));
}

TEST_CASE("[AI][Live] Anthropic Messages API with Haiku and Opus complete a tool round-trip") {
	if (live_env("ANTHROPIC_API_KEY").is_empty()) {
		MESSAGE("ANTHROPIC_API_KEY not set: skipped.");
		return;
	}
	run_live_agent(make_preset_provider("anthropic", "claude-haiku-5-5"));
	run_live_agent(make_preset_provider("anthropic", "claude-opus-5-5"));
}

TEST_CASE("[AI][Live] OpenAI Responses API completes a tool round-trip through the agent") {
	const String key = live_env("OPENAI_API_KEY");
	if (key.is_empty()) {
		MESSAGE("OPENAI_API_KEY not set: skipped.");
		return;
	}
	run_live_agent(make_preset_provider("openai"));
}

TEST_CASE("[AI][Live] Gemini API completes a tool round-trip through the agent") {
	String key = live_env("GEMINI_API_KEY");
	if (key.is_empty()) {
		key = live_env("GOOGLE_API_KEY");
	}
	if (key.is_empty()) {
		MESSAGE("GEMINI_API_KEY not set: skipped.");
		return;
	}
	run_live_agent(make_preset_provider("gemini"));
}

TEST_CASE("[AI][Live] Kimi API completes a tool round-trip through the agent") {
	const String key = live_env("MOONSHOT_API_KEY");
	if (key.is_empty()) {
		MESSAGE("MOONSHOT_API_KEY not set: skipped.");
		return;
	}
	run_live_agent(make_preset_provider("kimi"));
}

TEST_CASE("[AI][Live] Ollama completes a tool round-trip through the agent") {
	String host = live_env("OLLAMA_HOST");
	if (host.is_empty()) {
		MESSAGE("OLLAMA_HOST not set: skipped.");
		return;
	}
	if (!host.begins_with("http://") && !host.begins_with("https://")) {
		host = "http://" + host;
	}
	const String model = live_env("OLLAMA_MODEL");
	const AIProviderPreset *p = ai_find_provider_preset("ollama");
	run_live_agent(make_provider(AI_API_OPENAI_CHAT, host + "/v1", model.is_empty() ? String(p->default_model) : model, String()));
}

} // namespace TestAILive
