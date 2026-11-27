/**************************************************************************/
/*  test_ai_providers.h                                                   */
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
#include "../core/tools/ai_echo_tool.h"
#include "../providers/ai_provider.h"
#include "../providers/provider_anthropic.h"
#include "../providers/provider_gemini.h"
#include "../providers/provider_openai_chat.h"
#include "../providers/provider_openai_responses.h"
#include "support/ai_provider_harness.h"
#include "support/ai_sse_fixtures.h"
#include "support/live_tls.h"

#include "core/os/os.h"
#include "tests/test_macros.h"

namespace TestAIProviders {

using AIProviderTestUtil::json_response;
using AIProviderTestUtil::ProviderHarness;
using AIProviderTestUtil::sse_response;

// --- Shared assertions (each test keeps its own Arrange / Act / Assert) ---

static void assert_plain_text(const ProviderHarness &h) {
	REQUIRE(h.events.size() >= 3);
	CHECK(h.events[0].type == AIStreamEvent::MESSAGE_START);
	CHECK(h.count(AIStreamEvent::MESSAGE_START) == 1);
	CHECK(h.streamed_text() == "Hello world");
	CHECK(h.count(AIStreamEvent::ERROR) == 0);
	REQUIRE(h.last()->type == AIStreamEvent::MESSAGE_STOP);
	CHECK(h.last()->stop_reason == "end_turn");
	CHECK(int(h.last()->usage.get("input_tokens", -1)) == 25);
	CHECK(int(h.last()->usage.get("output_tokens", -1)) == 12);
	CHECK(int(h.last()->usage.get("cache_read_input_tokens", -1)) == 10);
	CHECK(h.count(AIStreamEvent::USAGE) >= 1);
	const AIMessage msg = h.final_message();
	CHECK(msg.role == AIMessage::ROLE_ASSISTANT);
	REQUIRE(msg.content.size() == 1);
	CHECK(msg.content[0].type == AIContentBlock::TEXT);
	CHECK(msg.get_text() == "Hello world");
}

// Returns the final message's TOOL_USE blocks after checking the two parallel echo calls.
static Vector<AIContentBlock> assert_two_tool_calls(const ProviderHarness &h) {
	Vector<AIContentBlock> uses;
	CHECK(h.count(AIStreamEvent::ERROR) == 0);
	CHECK(h.count(AIStreamEvent::TOOL_USE_START) == 2);
	REQUIRE(h.count(AIStreamEvent::TOOL_USE_STOP) == 2);
	const AIStreamEvent *a = h.find(AIStreamEvent::TOOL_USE_STOP, 0);
	const AIStreamEvent *b = h.find(AIStreamEvent::TOOL_USE_STOP, 1);
	CHECK(a->tool_name == "echo");
	CHECK(b->tool_name == "echo");
	CHECK_FALSE(a->tool_id.is_empty());
	CHECK(a->tool_id != b->tool_id);
	CHECK(String(a->tool_input.get("text", "")) == "a");
	CHECK(String(b->tool_input.get("text", "")) == "b");
	REQUIRE(h.last()->type == AIStreamEvent::MESSAGE_STOP);
	CHECK(h.last()->stop_reason == "tool_use");
	const AIMessage msg = h.final_message();
	for (const AIContentBlock &block : msg.content) {
		if (block.type == AIContentBlock::TOOL_USE) {
			uses.push_back(block);
		}
	}
	REQUIRE(uses.size() == 2);
	CHECK(uses[0].id == a->tool_id);
	CHECK(String(uses[0].input.get("text", "")) == "a");
	CHECK(String(uses[1].input.get("text", "")) == "b");
	return uses;
}

static const AIContentBlock *find_block(const AIMessage &p_msg, AIContentBlock::Type p_type) {
	for (const AIContentBlock &b : p_msg.content) {
		if (b.type == p_type) {
			return &b;
		}
	}
	return nullptr;
}

static void assert_http_error(const ProviderHarness &h, const String &p_expected_text) {
	CHECK(h.count(AIStreamEvent::MESSAGE_STOP) == 0);
	REQUIRE(h.last() != nullptr);
	REQUIRE(h.last()->type == AIStreamEvent::ERROR);
	CHECK(h.last()->http_status == 429);
	CHECK(h.last()->text.contains(p_expected_text));
	CHECK_FALSE(h.last()->text.contains(AIProviderTestUtil::TEST_KEY));
	CHECK_FALSE(h.provider->is_streaming());
}

static void assert_truncated(const ProviderHarness &h) {
	CHECK(h.count(AIStreamEvent::MESSAGE_STOP) == 0);
	REQUIRE(h.last() != nullptr);
	CHECK(h.last()->type == AIStreamEvent::ERROR);
	CHECK(h.count(AIStreamEvent::ERROR) == 1);
	CHECK_FALSE(h.provider->is_streaming());
}

static String first_half(const char *p_fixture) {
	const String s = p_fixture;
	return s.substr(0, s.length() / 2);
}

// History with a finished tool round: user text, assistant (thinking + text + tool_use), user tool_result.
static AIProviderRequest tool_round_request(const Dictionary &p_thinking_opaque, const Dictionary &p_tool_opaque) {
	AIProviderRequest req = ProviderHarness::default_request();
	AIMessage assistant;
	assistant.role = AIMessage::ROLE_ASSISTANT;
	AIContentBlock thinking;
	thinking.type = AIContentBlock::THINKING;
	thinking.text = "Need an echo.";
	thinking.opaque = p_thinking_opaque;
	assistant.content.push_back(thinking);
	assistant.content.push_back(AIContentBlock::make_text("Calling echo."));
	Dictionary input;
	input["text"] = "a";
	AIContentBlock use = AIContentBlock::make_tool_use("call_1", "echo", input);
	use.opaque = p_tool_opaque;
	assistant.content.push_back(use);
	req.messages.push_back(assistant);
	AIMessage result;
	result.role = AIMessage::ROLE_USER;
	AIContentBlock r;
	r.type = AIContentBlock::TOOL_RESULT;
	r.id = "call_1";
	r.text = "a";
	Dictionary img;
	img["media_type"] = "image/png";
	img["data"] = "iVBORw0KGgo=";
	r.images.push_back(img);
	result.content.push_back(r);
	req.messages.push_back(result);
	return req;
}

static AIProviderConfig test_config(const String &p_api) {
	AIProviderConfig cfg;
	cfg.api = p_api;
	cfg.model = "test-model";
	cfg.max_tokens = 1024;
	return cfg;
}

// --- Factory ---

TEST_CASE("[AI][Providers] Factory creates the adapter for each wire format and null for unknown ones") {
	// Arrange / Act
	const Ref<AIProvider> anthropic = AIProviderFactory::create(AI_API_ANTHROPIC);
	const Ref<AIProvider> responses = AIProviderFactory::create(AI_API_OPENAI_RESPONSES);
	const Ref<AIProvider> chat = AIProviderFactory::create(AI_API_OPENAI_CHAT);
	const Ref<AIProvider> gemini = AIProviderFactory::create(AI_API_GEMINI);
	const Ref<AIProvider> unknown = AIProviderFactory::create("nope");

	// Assert
	CHECK(Object::cast_to<AIProviderAnthropic>(anthropic.ptr()) != nullptr);
	CHECK(Object::cast_to<AIProviderOpenAIResponses>(responses.ptr()) != nullptr);
	CHECK(Object::cast_to<AIProviderOpenAIChat>(chat.ptr()) != nullptr);
	CHECK(Object::cast_to<AIProviderGemini>(gemini.ptr()) != nullptr);
	CHECK(unknown.is_null());
}

TEST_CASE("[AI][Providers] Every preset maps to an available adapter") {
	// Arrange
	int count = 0;
	const AIProviderPreset *presets = ai_get_provider_presets(&count);
	int missing = 0;

	// Act
	for (int i = 0; i < count; i++) {
		missing += AIProviderFactory::create(presets[i].api).is_null() ? 1 : 0;
	}

	// Assert
	CHECK(count >= 8);
	CHECK(missing == 0);
}

// --- Anthropic ---

TEST_CASE("[AI][Anthropic] Plain text stream ends with end_turn and the full message") {
	// Arrange
	ProviderHarness h(AI_API_ANTHROPIC);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::ANTHROPIC_TEXT));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_plain_text(h);
}

TEST_CASE("[AI][Anthropic] Request has the Messages API path, headers and body shape") {
	// Arrange
	ProviderHarness h(AI_API_ANTHROPIC);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::ANTHROPIC_TEXT));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	REQUIRE(h.has_request());
	CHECK(h.request().request_line == "POST /v1/messages HTTP/1.1");
	CHECK(h.has_header("x-api-key"));
	CHECK(h.has_header("anthropic-version"));
	CHECK_FALSE(h.has_header("authorization"));
	const Dictionary body = h.request_json();
	CHECK(String(body["model"]) == "test-model");
	CHECK(bool(body["stream"]));
	CHECK(int(body["max_tokens"]) == 1024);
	CHECK(String(Dictionary(Array(body["system"])[0])["text"]) == "You are a test.");
	const Array messages = body["messages"];
	REQUIRE(messages.size() == 1);
	CHECK(String(Dictionary(messages[0])["role"]) == "user");
	const Dictionary tool = Array(body["tools"])[0];
	CHECK(String(tool["name"]) == "echo");
	CHECK(String(Dictionary(tool["input_schema"])["type"]) == "object");
}

TEST_CASE("[AI][Anthropic] Two parallel tool calls stream with parsed inputs and a signed thinking block") {
	// Arrange
	ProviderHarness h(AI_API_ANTHROPIC);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::ANTHROPIC_TOOLS, 23));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_two_tool_calls(h);
	CHECK(h.streamed_text(AIStreamEvent::THINKING_DELTA) == "Two echoes.");
	CHECK(h.count(AIStreamEvent::TOOL_USE_DELTA) >= 2);
	const AIMessage msg = h.final_message();
	const AIContentBlock *thinking = find_block(msg, AIContentBlock::THINKING);
	REQUIRE(thinking != nullptr);
	CHECK(thinking->text == "Two echoes.");
	CHECK(String(thinking->opaque.get("signature", "")) == "SIG_ABC");
	CHECK(int(h.last()->usage.get("output_tokens", -1)) == 40);
}

TEST_CASE("[AI][Anthropic] HTTP 429 becomes an ERROR with the provider message") {
	// Arrange
	ProviderHarness h(AI_API_ANTHROPIC);
	REQUIRE(h.is_ready());
	h.server.add_response(json_response(429, AISSEFixtures::ANTHROPIC_ERROR_429));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_http_error(h, "exceeded your rate limit");
	CHECK(h.last()->text.contains("rate_limit_error"));
}

TEST_CASE("[AI][Anthropic] Stream that ends before message_stop becomes an ERROR") {
	// Arrange
	ProviderHarness h(AI_API_ANTHROPIC);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(first_half(AISSEFixtures::ANTHROPIC_TOOLS)));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_truncated(h);
}

TEST_CASE("[AI][Anthropic] Mid-stream overloaded error event becomes an ERROR with status 529") {
	// Arrange
	ProviderHarness h(AI_API_ANTHROPIC);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::ANTHROPIC_MIDSTREAM_ERROR));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	REQUIRE(h.last()->type == AIStreamEvent::ERROR);
	CHECK(h.last()->http_status == 529);
	CHECK(h.last()->text.contains("Overloaded"));
}

TEST_CASE("[AI][Anthropic] Connection dropped mid-stream becomes an ERROR") {
	// Arrange
	ProviderHarness h(AI_API_ANTHROPIC);
	REQUIRE(h.is_ready());
	FakeHTTPServer::Response r = sse_response(AISSEFixtures::ANTHROPIC_TEXT, 200, false);
	r.close_early = true;
	h.server.add_response(r);

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_truncated(h);
}

TEST_CASE("[AI][Anthropic] History round-trips thinking signature, tool_use and tool_result with images") {
	// Arrange
	Dictionary thinking_opaque;
	thinking_opaque["provider"] = "anthropic";
	thinking_opaque["signature"] = "SIG_ABC";
	const AIProviderRequest req = tool_round_request(thinking_opaque, Dictionary());

	// Act
	const Dictionary body = AIProviderAnthropic::build_body(test_config(AI_API_ANTHROPIC), req);

	// Assert
	const Array messages = body["messages"];
	REQUIRE(messages.size() == 3);
	const Array assistant = Dictionary(messages[1])["content"];
	REQUIRE(assistant.size() == 3);
	CHECK(String(Dictionary(assistant[0])["type"]) == "thinking");
	CHECK(String(Dictionary(assistant[0])["signature"]) == "SIG_ABC");
	CHECK(String(Dictionary(assistant[0])["thinking"]) == "Need an echo.");
	CHECK(String(Dictionary(assistant[2])["type"]) == "tool_use");
	CHECK(String(Dictionary(Dictionary(assistant[2])["input"])["text"]) == "a");
	const Dictionary result = Array(Dictionary(messages[2])["content"])[0];
	CHECK(String(result["type"]) == "tool_result");
	CHECK(String(result["tool_use_id"]) == "call_1");
	const Array parts = result["content"];
	REQUIRE(parts.size() == 2);
	CHECK(String(Dictionary(parts[1])["type"]) == "image");
	CHECK(String(Dictionary(Dictionary(parts[1])["source"])["type"]) == "base64");
}

TEST_CASE("[AI][Anthropic] Thinking from another provider is not sent back") {
	// Arrange
	Dictionary foreign;
	foreign["provider"] = "gemini";
	foreign["thought_signature"] = "X";
	const AIProviderRequest req = tool_round_request(foreign, Dictionary());

	// Act
	const Dictionary body = AIProviderAnthropic::build_body(test_config(AI_API_ANTHROPIC), req);

	// Assert
	const Array assistant = Dictionary(Array(body["messages"])[1])["content"];
	REQUIRE(assistant.size() == 2);
	CHECK(String(Dictionary(assistant[0])["type"]) == "text");
}

// --- OpenAI Responses ---

TEST_CASE("[AI][OpenAIResponses] Plain text stream ends with end_turn and the full message") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_RESPONSES);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::OPENAI_RESPONSES_TEXT));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_plain_text(h);
}

TEST_CASE("[AI][OpenAIResponses] Request has the Responses path, bearer auth and stateless body") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_RESPONSES);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::OPENAI_RESPONSES_TEXT));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	REQUIRE(h.has_request());
	CHECK(h.request().request_line == "POST /responses HTTP/1.1");
	CHECK(h.has_header("authorization"));
	const Dictionary body = h.request_json();
	CHECK(bool(body["stream"]));
	CHECK_FALSE(bool(body["store"]));
	CHECK(String(body["instructions"]) == "You are a test.");
	CHECK(int(body["max_output_tokens"]) == 1024);
	const Dictionary input = Array(body["input"])[0];
	CHECK(String(input["role"]) == "user");
	CHECK(String(Dictionary(Array(input["content"])[0])["type"]) == "input_text");
	const Dictionary tool = Array(body["tools"])[0];
	CHECK(String(tool["type"]) == "function");
	CHECK(String(tool["name"]) == "echo");
	CHECK(Dictionary(tool["parameters"]).has("properties"));
}

TEST_CASE("[AI][OpenAIResponses] Two parallel function calls stream with parsed inputs and a reasoning item") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_RESPONSES);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::OPENAI_RESPONSES_TOOLS, 29));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	const Vector<AIContentBlock> uses = assert_two_tool_calls(h);
	CHECK(uses[0].id == "call_a");
	CHECK(uses[1].id == "call_b");
	const AIMessage msg = h.final_message();
	const AIContentBlock *thinking = find_block(msg, AIContentBlock::THINKING);
	REQUIRE(thinking != nullptr);
	CHECK(String(Dictionary(thinking->opaque.get("item", Dictionary())).get("encrypted_content", "")) == "ENC_REASONING");
	CHECK(int(h.last()->usage.get("reasoning_tokens", -1)) == 8);
}

TEST_CASE("[AI][OpenAIResponses] HTTP 429 becomes an ERROR with the provider message") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_RESPONSES);
	REQUIRE(h.is_ready());
	h.server.add_response(json_response(429, AISSEFixtures::OPENAI_ERROR_429));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_http_error(h, "Rate limit reached");
}

TEST_CASE("[AI][OpenAIResponses] Stream that ends before response.completed becomes an ERROR") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_RESPONSES);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(first_half(AISSEFixtures::OPENAI_RESPONSES_TOOLS)));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_truncated(h);
}

TEST_CASE("[AI][OpenAIResponses] History becomes reasoning, function_call and function_call_output items") {
	// Arrange
	Dictionary item;
	item["type"] = "reasoning";
	item["id"] = "rs_1";
	item["summary"] = Array();
	item["encrypted_content"] = "ENC";
	Dictionary thinking_opaque;
	thinking_opaque["provider"] = "openai_responses";
	thinking_opaque["item"] = item;
	const AIProviderRequest req = tool_round_request(thinking_opaque, Dictionary());

	// Act
	const Dictionary body = AIProviderOpenAIResponses::build_body(test_config(AI_API_OPENAI_RESPONSES), req);

	// Assert
	const Array input = body["input"];
	REQUIRE(input.size() == 5);
	CHECK(String(Dictionary(input[1])["type"]) == "reasoning");
	CHECK(String(Dictionary(input[1])["encrypted_content"]) == "ENC");
	CHECK(String(Dictionary(input[2])["role"]) == "assistant");
	const Dictionary call = input[3];
	CHECK(String(call["type"]) == "function_call");
	CHECK(String(call["call_id"]) == "call_1");
	CHECK(String(call["arguments"]).contains("\"text\""));
	const Dictionary output = input[4];
	CHECK(String(output["type"]) == "function_call_output");
	CHECK(String(output["call_id"]) == "call_1");
	CHECK(Array(output["output"]).size() == 2);
}

// --- OpenAI Chat Completions ---

TEST_CASE("[AI][OpenAIChat] Plain text stream ends with end_turn after the usage chunk") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_CHAT);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::OPENAI_CHAT_TEXT));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_plain_text(h);
}

TEST_CASE("[AI][OpenAIChat] Request has the chat path, bearer auth, usage option and tools") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_CHAT);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::OPENAI_CHAT_TEXT));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	REQUIRE(h.has_request());
	CHECK(h.request().request_line == "POST /chat/completions HTTP/1.1");
	CHECK(h.has_header("authorization"));
	const Dictionary body = h.request_json();
	CHECK(bool(body["stream"]));
	CHECK(bool(Dictionary(body["stream_options"])["include_usage"]));
	const Array messages = body["messages"];
	REQUIRE(messages.size() == 2);
	CHECK(String(Dictionary(messages[0])["role"]) == "system");
	CHECK(String(Dictionary(messages[1])["content"]) == "Say hello.");
	const Dictionary tool = Array(body["tools"])[0];
	CHECK(String(tool["type"]) == "function");
	CHECK(String(Dictionary(tool["function"])["name"]) == "echo");
}

TEST_CASE("[AI][OpenAIChat] Empty key omits auth and stream_usage false drops stream_options") {
	// Arrange
	Dictionary extra;
	extra["stream_usage"] = false;
	ProviderHarness h(AI_API_OPENAI_CHAT, extra);
	REQUIRE(h.is_ready());
	AIProviderConfig cfg = h.provider->get_config();
	cfg.api_key = String();
	h.provider->configure(cfg);
	h.server.add_response(sse_response(AISSEFixtures::OPENAI_CHAT_TEXT));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	CHECK_FALSE(h.has_header("authorization"));
	CHECK_FALSE(h.request_json().has("stream_options"));
}

TEST_CASE("[AI][OpenAIChat] Interleaved tool call fragments assemble into two calls with reasoning") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_CHAT);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::OPENAI_CHAT_TOOLS, 31));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	const Vector<AIContentBlock> uses = assert_two_tool_calls(h);
	CHECK(uses[0].id == "call_a");
	CHECK(h.streamed_text(AIStreamEvent::THINKING_DELTA) == "Two echoes.");
	const AIMessage msg = h.final_message();
	const AIContentBlock *thinking = find_block(msg, AIContentBlock::THINKING);
	REQUIRE(thinking != nullptr);
	CHECK(String(thinking->opaque.get("provider", "")) == "openai_chat");
	CHECK(int(h.last()->usage.get("input_tokens", -1)) == 40);
}

TEST_CASE("[AI][OpenAIChat] HTTP 429 becomes an ERROR with the provider message") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_CHAT);
	REQUIRE(h.is_ready());
	h.server.add_response(json_response(429, AISSEFixtures::OPENAI_ERROR_429));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_http_error(h, "Rate limit reached");
}

TEST_CASE("[AI][OpenAIChat] Stream that ends before finish_reason and [DONE] becomes an ERROR") {
	// Arrange
	ProviderHarness h(AI_API_OPENAI_CHAT);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(first_half(AISSEFixtures::OPENAI_CHAT_TOOLS)));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_truncated(h);
}

TEST_CASE("[AI][OpenAIChat] History becomes assistant tool_calls with reasoning_content and tool messages") {
	// Arrange
	Dictionary thinking_opaque;
	thinking_opaque["provider"] = "openai_chat";
	const AIProviderRequest req = tool_round_request(thinking_opaque, Dictionary());

	// Act
	const Dictionary body = AIProviderOpenAIChat::build_body(test_config(AI_API_OPENAI_CHAT), req);

	// Assert
	const Array messages = body["messages"];
	REQUIRE(messages.size() == 5); // system, user, assistant, tool, user (tool images).
	const Dictionary assistant = messages[2];
	CHECK(String(assistant["role"]) == "assistant");
	CHECK(String(assistant["content"]) == "Calling echo.");
	CHECK(String(assistant["reasoning_content"]) == "Need an echo.");
	const Dictionary call = Array(assistant["tool_calls"])[0];
	CHECK(String(call["id"]) == "call_1");
	CHECK(String(Dictionary(call["function"])["arguments"]).contains("\"text\""));
	const Dictionary tool = messages[3];
	CHECK(String(tool["role"]) == "tool");
	CHECK(String(tool["tool_call_id"]) == "call_1");
	const Dictionary images = messages[4];
	CHECK(String(images["role"]) == "user");
	CHECK(String(Dictionary(Array(images["content"])[1])["type"]) == "image_url");
}

TEST_CASE("[AI][OpenAIChat] finish_reason mapping covers tool calls, length and stop") {
	CHECK(AIProviderOpenAIChat::map_finish_reason("tool_calls", false) == "tool_use");
	CHECK(AIProviderOpenAIChat::map_finish_reason("stop", true) == "tool_use");
	CHECK(AIProviderOpenAIChat::map_finish_reason("length", false) == "max_tokens");
	CHECK(AIProviderOpenAIChat::map_finish_reason("stop", false) == "end_turn");
}

// --- Gemini ---

TEST_CASE("[AI][Gemini] Plain text stream ends with end_turn at the end of the body") {
	// Arrange
	ProviderHarness h(AI_API_GEMINI);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::GEMINI_TEXT));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_plain_text(h);
}

TEST_CASE("[AI][Gemini] Request has the streamGenerateContent path, key header and body shape") {
	// Arrange
	ProviderHarness h(AI_API_GEMINI);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::GEMINI_TEXT));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	REQUIRE(h.has_request());
	CHECK(h.request().request_line == "POST /models/test-model:streamGenerateContent?alt=sse HTTP/1.1");
	CHECK(h.has_header("x-goog-api-key"));
	CHECK_FALSE(h.has_header("authorization"));
	const Dictionary body = h.request_json();
	const Dictionary content = Array(body["contents"])[0];
	CHECK(String(content["role"]) == "user");
	CHECK(String(Dictionary(Array(content["parts"])[0])["text"]) == "Say hello.");
	CHECK(String(Dictionary(Array(Dictionary(body["systemInstruction"])["parts"])[0])["text"]) == "You are a test.");
	const Dictionary decl = Array(Dictionary(Array(body["tools"])[0])["functionDeclarations"])[0];
	CHECK(String(decl["name"]) == "echo");
	CHECK(int(Dictionary(body["generationConfig"])["maxOutputTokens"]) == 1024);
}

TEST_CASE("[AI][Gemini] Two function calls get distinct synthesized ids and keep the thought signature") {
	// Arrange
	ProviderHarness h(AI_API_GEMINI);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(AISSEFixtures::GEMINI_TOOLS, 37));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	const Vector<AIContentBlock> uses = assert_two_tool_calls(h);
	CHECK(String(uses[0].opaque.get("thought_signature", "")) == "GSIG_1");
	CHECK_FALSE(uses[1].opaque.has("thought_signature"));
	CHECK(h.streamed_text(AIStreamEvent::THINKING_DELTA) == "Two echoes.");
	CHECK(int(h.last()->usage.get("output_tokens", -1)) == 30);
}

TEST_CASE("[AI][Gemini] HTTP 429 becomes an ERROR with the provider message") {
	// Arrange
	ProviderHarness h(AI_API_GEMINI);
	REQUIRE(h.is_ready());
	h.server.add_response(json_response(429, AISSEFixtures::GEMINI_ERROR_429));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_http_error(h, "Resource has been exhausted");
	CHECK(h.last()->text.contains("RESOURCE_EXHAUSTED"));
}

TEST_CASE("[AI][Gemini] Stream that ends without a finishReason becomes an ERROR") {
	// Arrange
	ProviderHarness h(AI_API_GEMINI);
	REQUIRE(h.is_ready());
	h.server.add_response(sse_response(first_half(AISSEFixtures::GEMINI_TOOLS)));

	// Act
	REQUIRE(h.run() == OK);

	// Assert
	assert_truncated(h);
}

TEST_CASE("[AI][Gemini] History maps tool results to functionResponse by name and returns the signature") {
	// Arrange
	Dictionary tool_opaque;
	tool_opaque["provider"] = "gemini";
	tool_opaque["thought_signature"] = "GSIG_1";
	const AIProviderRequest req = tool_round_request(Dictionary(), tool_opaque);

	// Act
	const Dictionary body = AIProviderGemini::build_body(test_config(AI_API_GEMINI), req);

	// Assert
	const Array contents = body["contents"];
	REQUIRE(contents.size() == 3);
	const Dictionary model = contents[1];
	CHECK(String(model["role"]) == "model");
	const Array model_parts = model["parts"];
	REQUIRE(model_parts.size() == 2); // Unsigned thinking is dropped.
	const Dictionary call_part = model_parts[1];
	CHECK(String(Dictionary(call_part["functionCall"])["name"]) == "echo");
	CHECK_FALSE(Dictionary(call_part["functionCall"]).has("id")); // The id was synthesized.
	CHECK(String(call_part["thoughtSignature"]) == "GSIG_1");
	const Array result_parts = Dictionary(contents[2])["parts"];
	REQUIRE(result_parts.size() == 2);
	const Dictionary response = Dictionary(result_parts[0])["functionResponse"];
	CHECK(String(response["name"]) == "echo");
	CHECK(String(Dictionary(response["response"])["output"]) == "a");
	CHECK(Dictionary(result_parts[1]).has("inlineData"));
}

TEST_CASE("[AI][Gemini] Schema sanitizer keeps the supported subset and drops the rest") {
	// Arrange
	Dictionary name_prop;
	name_prop["type"] = "string";
	name_prop["default"] = "x";
	Array nullable_type;
	nullable_type.push_back("integer");
	nullable_type.push_back("null");
	Dictionary count_prop;
	count_prop["type"] = nullable_type;
	Dictionary props;
	props["name"] = name_prop;
	props["count"] = count_prop;
	Array required;
	required.push_back("name");
	required.push_back("missing");
	Dictionary schema;
	schema["$schema"] = "http://json-schema.org/draft-07/schema#";
	schema["type"] = "object";
	schema["additionalProperties"] = false;
	schema["properties"] = props;
	schema["required"] = required;

	// Act
	const Dictionary out = AIProviderGemini::sanitize_schema(schema);

	// Assert
	CHECK_FALSE(out.has("$schema"));
	CHECK_FALSE(out.has("additionalProperties"));
	CHECK(String(out["type"]) == "object");
	const Dictionary out_props = out["properties"];
	CHECK_FALSE(Dictionary(out_props["name"]).has("default"));
	CHECK(String(Dictionary(out_props["count"])["type"]) == "integer");
	CHECK(bool(Dictionary(out_props["count"])["nullable"]));
	CHECK(Array(out["required"]).size() == 1);
}

// --- Live smoke tests (real providers; skipped without credentials in the environment) ---

static void run_live_echo(const String &p_api, const String &p_base_url, const String &p_model, const String &p_key) {
	// Arrange
	ai_live_ensure_tls_certificates();
	Ref<AIProvider> provider = AIProviderFactory::create(p_api);
	CHECK(provider.is_valid());
	if (provider.is_null()) {
		return;
	}
	AIProviderConfig cfg;
	cfg.api = p_api;
	cfg.base_url = p_base_url;
	cfg.model = p_model;
	cfg.api_key = p_key;
	cfg.max_tokens = 2048;
	provider->configure(cfg);
	AIProviderRequest req;
	req.system = "You are a test harness. Always use the provided tool.";
	req.messages.push_back(AIMessage::make_user_text("Call the echo tool with text \"ping\"."));
	Ref<AIEchoTool> echo;
	echo.instantiate();
	req.tools.push_back(echo->get_spec());
	LocalVector<AIStreamEvent> events;

	// Act
	const Error start_err = provider->start_stream(req);
	CHECK(start_err == OK);
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + 180000;
	while (provider->is_streaming() && OS::get_singleton()->get_ticks_msec() < deadline) {
		provider->poll(events);
		OS::get_singleton()->delay_usec(10000);
	}
	provider->cancel();

	// Assert
	bool got_tool_stop = false;
	String error;
	for (const AIStreamEvent &ev : events) {
		got_tool_stop = got_tool_stop || (ev.type == AIStreamEvent::TOOL_USE_STOP && ev.tool_name == "echo");
		if (ev.type == AIStreamEvent::ERROR) {
			error = ev.text;
		}
	}
	INFO("Provider error: ", error);
	CHECK(got_tool_stop);
}

static String live_env(const char *p_name) {
	return OS::get_singleton()->get_environment(p_name);
}

TEST_CASE("[AI][Live] Anthropic calls the echo tool") {
	const String key = live_env("ANTHROPIC_API_KEY");
	if (key.is_empty()) {
		MESSAGE("ANTHROPIC_API_KEY not set: skipped.");
		return;
	}
	const AIProviderPreset *p = ai_find_provider_preset("anthropic");
	run_live_echo(AI_API_ANTHROPIC, p->base_url, p->default_model, key);
}

TEST_CASE("[AI][Live] OpenAI calls the echo tool") {
	const String key = live_env("OPENAI_API_KEY");
	if (key.is_empty()) {
		MESSAGE("OPENAI_API_KEY not set: skipped.");
		return;
	}
	const AIProviderPreset *p = ai_find_provider_preset("openai");
	run_live_echo(AI_API_OPENAI_RESPONSES, p->base_url, p->default_model, key);
}

TEST_CASE("[AI][Live] Gemini calls the echo tool") {
	const String key = live_env("GEMINI_API_KEY");
	if (key.is_empty()) {
		MESSAGE("GEMINI_API_KEY not set: skipped.");
		return;
	}
	const AIProviderPreset *p = ai_find_provider_preset("gemini");
	run_live_echo(AI_API_GEMINI, p->base_url, p->default_model, key);
}

TEST_CASE("[AI][Live] Kimi calls the echo tool") {
	const String key = live_env("MOONSHOT_API_KEY");
	if (key.is_empty()) {
		MESSAGE("MOONSHOT_API_KEY not set: skipped.");
		return;
	}
	const AIProviderPreset *p = ai_find_provider_preset("kimi");
	run_live_echo(AI_API_OPENAI_CHAT, p->base_url, p->default_model, key);
}

TEST_CASE("[AI][Live] Ollama calls the echo tool") {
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
	run_live_echo(AI_API_OPENAI_CHAT, host + "/v1", model.is_empty() ? String(p->default_model) : model, String());
}

} // namespace TestAIProviders
