/**************************************************************************/
/*  test_ai_agent.h                                                       */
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

#include "../agent/ai_agent_session.h"
#include "../agent/ai_conversation.h"
#include "../agent/ai_system_prompt.h"
#include "../core/ai_ops_executor.h"
#include "../core/ai_tool_registry.h"
#include "../core/tools/ai_echo_tool.h"
#include "../editor/ai_chat_dock.h"
#include "support/mock_provider.h"
#include "support/temp_data_dir.h"

#include "core/io/file_access.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "tests/test_macros.h"

namespace TestAIAgent {

// Records every signal of a session.
class AgentSignalLog : public Object {
public:
	String text;
	String thinking;
	Vector<Dictionary> tools_requested;
	Vector<Dictionary> tools_finished;
	int turns_finished = 0;
	Vector<String> statuses;
	Vector<String> errors;
	Vector<String> finished;

	void on_text(const String &p_text) { text += p_text; }
	void on_thinking(const String &p_text) { thinking += p_text; }
	void on_tool_requested(const Dictionary &p_info) { tools_requested.push_back(p_info); }
	void on_tool_finished(const Dictionary &p_info) { tools_finished.push_back(p_info); }
	void on_turn_finished(const Dictionary &p_usage) { turns_finished++; }
	void on_status(const String &p_status) { statuses.push_back(p_status); }
	void on_error(const String &p_message) { errors.push_back(p_message); }
	void on_finished(const String &p_reason) { finished.push_back(p_reason); }

	void connect_to(const Ref<AIAgentSession> &p_session) {
		p_session->connect("text_delta", callable_mp(this, &AgentSignalLog::on_text));
		p_session->connect("thinking_delta", callable_mp(this, &AgentSignalLog::on_thinking));
		p_session->connect("tool_requested", callable_mp(this, &AgentSignalLog::on_tool_requested));
		p_session->connect("tool_finished", callable_mp(this, &AgentSignalLog::on_tool_finished));
		p_session->connect("turn_finished", callable_mp(this, &AgentSignalLog::on_turn_finished));
		p_session->connect("status_changed", callable_mp(this, &AgentSignalLog::on_status));
		p_session->connect("error", callable_mp(this, &AgentSignalLog::on_error));
		p_session->connect("finished", callable_mp(this, &AgentSignalLog::on_finished));
	}
};

// Answers approval requests with a fixed decision.
class ApprovalResponder : public Object {
public:
	bool approve = false;
	Vector<uint64_t> requested;

	void on_approval_requested(uint64_t p_op_id, const Dictionary &p_info) {
		requested.push_back(p_op_id);
		AIOpsExecutor::get_singleton()->resolve_approval(p_op_id, approve);
	}
};

class AgentTestWriteTool : public AITool {
public:
	int runs = 0;
	virtual String get_name() const override { return "test_agent_write"; }
	virtual AIRisk get_risk() const override { return AIRisk::WRITE_FS; }
	virtual AIToolResult execute(const Dictionary &p_args, const AIToolContext &p_context) override {
		runs++;
		return AIToolResult::ok("written");
	}
};

// Drives the session and the executor like the editor does every frame.
static void run_until_idle(const Ref<AIAgentSession> &p_session, int p_max_frames = 1000) {
	for (int i = 0; i < p_max_frames && p_session->is_running(); i++) {
		p_session->process();
		AIOpsExecutor::get_singleton()->poll(1000000);
	}
}

static Dictionary echo_input(const String &p_text) {
	Dictionary d;
	d["text"] = p_text;
	return d;
}

static const AIContentBlock *find_block(const AIMessage &p_message, AIContentBlock::Type p_type) {
	for (const AIContentBlock &b : p_message.content) {
		if (b.type == p_type) {
			return &b;
		}
	}
	return nullptr;
}

TEST_CASE("[AI][Agent] Text-only turn streams its text and finishes with end_turn") {
	// Arrange
	Ref<AIMockProvider> provider;
	provider.instantiate();
	provider->turns.push_back(AIMockProvider::text_turn("Hello there"));
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);
	session->set_system_prompt("system");
	AgentSignalLog log;
	log.connect_to(session);

	// Act
	const Error err = session->send_user_message("Hi");
	run_until_idle(session);

	// Assert
	CHECK(err == OK);
	CHECK_FALSE(session->is_running());
	CHECK(log.text == "Hello there");
	CHECK(log.turns_finished == 1);
	REQUIRE(log.finished.size() == 1);
	CHECK(log.finished[0] == AI_AGENT_STOP_END_TURN);
	CHECK(log.errors.is_empty());
	REQUIRE(provider->requests.size() == 1);
	CHECK(provider->requests[0].system == "system");
	CHECK(provider->requests[0].messages.size() == 1);
	const Ref<AIConversation> conv = session->get_conversation();
	REQUIRE(conv.is_valid());
	REQUIRE(conv->get_message_count() == 2);
	CHECK(conv->get_messages()[1].role == AIMessage::ROLE_ASSISTANT);
	CHECK(conv->get_messages()[1].get_text() == "Hello there");
	CHECK(conv->get_title() == "Hi");
	CHECK(int(session->get_usage_totals()["output_tokens"]) == 5);
}

TEST_CASE("[AI][Agent] Tool call runs the echo tool and the next turn receives its result") {
	// Arrange
	AIToolRegistry::get_singleton()->register_tool(memnew(AIEchoTool));
	Ref<AIMockProvider> provider;
	provider.instantiate();
	provider->turns.push_back(AIMockProvider::tool_turn("toolu_1", "echo", echo_input("ping")));
	provider->turns.push_back(AIMockProvider::text_turn("Echo said ping."));
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);
	AgentSignalLog log;
	log.connect_to(session);

	// Act
	session->send_user_message("Call echo");
	run_until_idle(session);

	// Assert
	REQUIRE(provider->requests.size() == 2);
	const AIMessage &last = provider->requests[1].messages[provider->requests[1].messages.size() - 1];
	CHECK(last.role == AIMessage::ROLE_USER);
	const AIContentBlock *result = find_block(last, AIContentBlock::TOOL_RESULT);
	REQUIRE(result != nullptr);
	CHECK(result->id == "toolu_1");
	CHECK(result->text == "ping");
	CHECK_FALSE(result->is_error);
	REQUIRE(log.tools_requested.size() == 1);
	CHECK(String(log.tools_requested[0]["name"]) == "echo");
	REQUIRE(log.tools_finished.size() == 1);
	CHECK(String(Dictionary(log.tools_finished[0]["result"])["text"]) == "ping");
	CHECK(log.turns_finished == 2);
	CHECK(session->get_last_stop_reason() == AI_AGENT_STOP_END_TURN);
	CHECK(session->get_conversation()->get_message_count() == 4);
	CHECK(int(session->get_usage_totals()["input_tokens"]) == 30);

	AIToolRegistry::get_singleton()->unregister_tool("echo");
}

TEST_CASE("[AI][Agent] Denied approval sends an error result to the model") {
	// Arrange
	Ref<AgentTestWriteTool> tool;
	tool.instantiate();
	AIToolRegistry::get_singleton()->register_tool(tool);
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	executor->set_approval_mode(AIApprovalMode::AUTO_UNDOABLE);
	ApprovalResponder responder;
	responder.approve = false;
	const Callable on_approval = callable_mp(&responder, &ApprovalResponder::on_approval_requested);
	executor->connect("approval_requested", on_approval);
	Ref<AIMockProvider> provider;
	provider.instantiate();
	provider->turns.push_back(AIMockProvider::tool_turn("toolu_w", "test_agent_write", Dictionary()));
	provider->turns.push_back(AIMockProvider::text_turn("Understood."));
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);

	// Act
	session->send_user_message("Write a file");
	run_until_idle(session);

	// Assert
	executor->disconnect("approval_requested", on_approval);
	AIToolRegistry::get_singleton()->unregister_tool("test_agent_write");
	CHECK(responder.requested.size() == 1);
	CHECK(tool->runs == 0);
	REQUIRE(provider->requests.size() == 2);
	const AIMessage &last = provider->requests[1].messages[provider->requests[1].messages.size() - 1];
	const AIContentBlock *result = find_block(last, AIContentBlock::TOOL_RESULT);
	REQUIRE(result != nullptr);
	CHECK(result->is_error);
	CHECK(session->get_last_stop_reason() == AI_AGENT_STOP_END_TURN);
}

TEST_CASE("[AI][Agent] Reaching max_turns stops the loop after the limit") {
	// Arrange
	AIToolRegistry::get_singleton()->register_tool(memnew(AIEchoTool));
	Ref<AIMockProvider> provider;
	provider.instantiate();
	for (int i = 0; i < 5; i++) {
		provider->turns.push_back(AIMockProvider::tool_turn("toolu_" + itos(i), "echo", echo_input("again")));
	}
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);
	session->set_max_turns(2);
	AgentSignalLog log;
	log.connect_to(session);

	// Act
	session->send_user_message("Loop forever");
	run_until_idle(session);

	// Assert
	AIToolRegistry::get_singleton()->unregister_tool("echo");
	CHECK_FALSE(session->is_running());
	CHECK(provider->requests.size() == 2);
	CHECK(session->get_last_stop_reason() == AI_AGENT_STOP_MAX_TURNS);
	CHECK(log.errors.size() == 1);
	// The last tool results are kept, so the conversation can be continued.
	const Ref<AIConversation> conv = session->get_conversation();
	CHECK(find_block(conv->get_messages()[conv->get_message_count() - 1], AIContentBlock::TOOL_RESULT) != nullptr);
}

TEST_CASE("[AI][Agent] stop() while streaming cancels the provider and keeps the partial text") {
	// Arrange
	Ref<AIMockProvider> provider;
	provider.instantiate();
	provider->turns.push_back(AIMockProvider::text_turn("A long answer"));
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);
	AgentSignalLog log;
	log.connect_to(session);
	session->send_user_message("Tell me a story");
	session->process(); // MESSAGE_START
	session->process(); // First text delta.
	provider->hold = true;
	session->process();

	// Act
	session->stop();

	// Assert
	CHECK_FALSE(session->is_running());
	CHECK(provider->cancel_count == 1);
	REQUIRE(log.finished.size() == 1);
	CHECK(log.finished[0] == AI_AGENT_STOP_USER);
	const Ref<AIConversation> conv = session->get_conversation();
	REQUIRE(conv->get_message_count() == 2);
	CHECK(conv->get_messages()[1].get_text() == "A long");
}

TEST_CASE("[AI][Agent] stop() while tools are queued cancels them and records error results") {
	// Arrange
	AIToolRegistry::get_singleton()->register_tool(memnew(AIEchoTool));
	Ref<AIMockProvider> provider;
	provider.instantiate();
	provider->events_per_poll = 100;
	provider->turns.push_back(AIMockProvider::tool_turn("toolu_c", "echo", echo_input("never")));
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);
	AgentSignalLog log;
	log.connect_to(session);
	session->send_user_message("Run a tool");
	session->process(); // Whole response: the echo call is submitted but not run yet.
	REQUIRE(session->get_state() == AIAgentSession::STATE_WAITING_TOOLS);

	// Act
	session->stop();
	AIOpsExecutor::get_singleton()->poll(1000000);
	session->process();

	// Assert
	AIToolRegistry::get_singleton()->unregister_tool("echo");
	CHECK_FALSE(session->is_running());
	CHECK(provider->requests.size() == 1);
	REQUIRE(log.tools_finished.size() == 1);
	CHECK(bool(Dictionary(log.tools_finished[0]["result"])["is_error"]));
	const Ref<AIConversation> conv = session->get_conversation();
	const AIContentBlock *result = find_block(conv->get_messages()[conv->get_message_count() - 1], AIContentBlock::TOOL_RESULT);
	REQUIRE(result != nullptr);
	CHECK(result->is_error);
	CHECK(result->text != "never");
}

TEST_CASE("[AI][Agent] HTTP 429 is retried and the retry succeeds") {
	// Arrange
	Ref<AIMockProvider> provider;
	provider.instantiate();
	Vector<AIStreamEvent> rate_limited;
	rate_limited.push_back(AIMockProvider::error(429, "rate_limit_error: slow down"));
	provider->turns.push_back(rate_limited);
	provider->turns.push_back(AIMockProvider::text_turn("Done"));
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);
	session->set_retry_base_delay_usec(0);
	AgentSignalLog log;
	log.connect_to(session);

	// Act
	session->send_user_message("Hi");
	run_until_idle(session);

	// Assert
	CHECK(provider->requests.size() == 2);
	CHECK(log.statuses.has(AI_AGENT_STATUS_RETRYING));
	CHECK(log.errors.is_empty());
	CHECK(session->get_last_stop_reason() == AI_AGENT_STOP_END_TURN);
	CHECK(session->get_turn_count() == 1);
	CHECK(session->get_conversation()->get_message_count() == 2);
}

TEST_CASE("[AI][Agent] Persistent overload gives up after three retries with an error") {
	// Arrange
	Ref<AIMockProvider> provider;
	provider.instantiate();
	for (int i = 0; i < 5; i++) {
		Vector<AIStreamEvent> overloaded;
		overloaded.push_back(AIMockProvider::error(529, "overloaded_error"));
		provider->turns.push_back(overloaded);
	}
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);
	session->set_retry_base_delay_usec(0);
	AgentSignalLog log;
	log.connect_to(session);

	// Act
	session->send_user_message("Hi");
	run_until_idle(session);

	// Assert
	CHECK(provider->requests.size() == 1 + AIAgentSession::MAX_RETRIES);
	CHECK(log.errors.size() == 1);
	CHECK(session->get_last_stop_reason() == AI_AGENT_STOP_ERROR);
}

TEST_CASE("[AI][Agent] Non-retryable error is surfaced without retrying") {
	// Arrange
	Ref<AIMockProvider> provider;
	provider.instantiate();
	Vector<AIStreamEvent> unauthorized;
	unauthorized.push_back(AIMockProvider::error(401, "invalid x-api-key"));
	provider->turns.push_back(unauthorized);
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);
	session->set_retry_base_delay_usec(0);
	AgentSignalLog log;
	log.connect_to(session);

	// Act
	session->send_user_message("Hi");
	run_until_idle(session);

	// Assert
	CHECK(provider->requests.size() == 1);
	REQUIRE(log.errors.size() == 1);
	CHECK(log.errors[0].contains("401"));
	CHECK(session->get_last_stop_reason() == AI_AGENT_STOP_ERROR);
}

TEST_CASE("[AI][Agent] max_tokens stop reason is reported") {
	// Arrange
	Ref<AIMockProvider> provider;
	provider.instantiate();
	provider->turns.push_back(AIMockProvider::text_turn("Cut o", "max_tokens"));
	Ref<AIAgentSession> session;
	session.instantiate();
	session->set_provider(provider);

	// Act
	session->send_user_message("Write a lot");
	run_until_idle(session);

	// Assert
	CHECK(session->get_last_stop_reason() == AI_AGENT_STOP_MAX_TOKENS);
}

TEST_CASE("[AI][Agent] Very large tool output is truncated with a note") {
	// Arrange
	const String big = String("x").repeat(AIAgentSession::TOOL_RESULT_MAX_CHARS + 1000);

	// Act
	const String out = AIAgentSession::truncate_tool_text(big);
	const String small = AIAgentSession::truncate_tool_text("short");

	// Assert
	CHECK(out.length() < big.length());
	CHECK(out.begins_with(String("x").repeat(100)));
	CHECK(out.contains("truncated"));
	CHECK(small == "short");
}

TEST_CASE("[AI][Agent] Retryable errors are 429, 5xx and overloaded only") {
	CHECK(AIAgentSession::is_retryable_error(429, ""));
	CHECK(AIAgentSession::is_retryable_error(503, ""));
	CHECK(AIAgentSession::is_retryable_error(0, "Overloaded"));
	CHECK_FALSE(AIAgentSession::is_retryable_error(400, "bad request"));
	CHECK_FALSE(AIAgentSession::is_retryable_error(401, "invalid key"));
}

TEST_CASE("[AI][Conversation] Save and load round trip keeps messages, title and usage") {
	// Arrange
	AITempDataDir data_dir("conversation_roundtrip");
	Ref<AIConversation> conv;
	conv.instantiate();
	conv->set_provider_id("anthropic");
	conv->set_model("test-model");
	conv->add_message(AIMessage::make_user_text("\n  Make the player jump higher\nplease"));
	AIMessage reply;
	reply.role = AIMessage::ROLE_ASSISTANT;
	reply.content.push_back(AIContentBlock::make_text("Sure."));
	reply.content.push_back(AIContentBlock::make_tool_use("toolu_9", "echo", echo_input("hi")));
	conv->add_message(reply);
	Dictionary usage;
	usage["input_tokens"] = 12;
	conv->add_usage(usage);
	conv->add_usage(usage);

	// Act
	const Error err = conv->save("testproject");
	const Ref<AIConversation> loaded = AIConversation::load(conv->get_id(), "testproject");
	const Array listed = AIConversation::list_conversations("testproject");

	// Assert
	CHECK(err == OK);
	REQUIRE(loaded.is_valid());
	CHECK(loaded->get_title() == "Make the player jump higher");
	CHECK(loaded->get_provider_id() == "anthropic");
	CHECK(loaded->get_model() == "test-model");
	REQUIRE(loaded->get_message_count() == 2);
	CHECK(loaded->get_messages()[0].get_text() == "\n  Make the player jump higher\nplease");
	const AIContentBlock *tool_use = find_block(loaded->get_messages()[1], AIContentBlock::TOOL_USE);
	REQUIRE(tool_use != nullptr);
	CHECK(tool_use->id == "toolu_9");
	CHECK(String(tool_use->input["text"]) == "hi");
	CHECK(int(loaded->get_usage()["input_tokens"]) == 24);
	REQUIRE(listed.size() == 1);
	CHECK(String(Dictionary(listed[0])["id"]) == conv->get_id());
	CHECK(AIConversation::list_conversations("otherproject").is_empty());
}

#ifdef UNIX_ENABLED
TEST_CASE("[AI][Conversation] Saved conversation file is readable by its owner only") {
	// Arrange
	AITempDataDir data_dir("conversation_permissions");
	Ref<AIConversation> conv;
	conv.instantiate();
	conv->add_message(AIMessage::make_user_text("private project details"));

	// Act
	const Error err = conv->save("testproject");
	const String path = AIConversation::get_conversations_dir("testproject").path_join(conv->get_id() + ".json");
	const int64_t perms = int64_t(FileAccess::get_unix_permissions(path)) & 0777;

	// Assert
	CHECK(err == OK);
	CHECK(perms == 0600);
}
#endif

TEST_CASE("[AI][Conversation] Ids that could escape the folder are rejected") {
	// Arrange
	AITempDataDir data_dir("conversation_ids");

	// Act
	ERR_PRINT_OFF;
	const Ref<AIConversation> loaded = AIConversation::load("../../credentials", "testproject");
	ERR_PRINT_ON;

	// Assert
	CHECK(loaded.is_null());
	CHECK_FALSE(AIConversation::is_valid_id("a/b"));
	CHECK_FALSE(AIConversation::is_valid_id(".."));
	CHECK(AIConversation::is_valid_id(AIConversation::generate_id()));
}

TEST_CASE("[AI][SystemPrompt] Prompt includes version, project, scene and extra instructions") {
	// Arrange
	AISystemPrompt::Context ctx;
	ctx.godot_version = "4.8.test";
	ctx.project_name = "Space Goats";
	ctx.edited_scene_path = "res://levels/moon.tscn";
	ctx.extra_instructions = "Always answer in French.";

	// Act
	const String prompt = AISystemPrompt::build(ctx);

	// Assert
	CHECK(prompt.contains("Godot"));
	CHECK(prompt.contains("4.8.test"));
	CHECK(prompt.contains("Space Goats"));
	CHECK(prompt.contains("res://levels/moon.tscn"));
	CHECK(prompt.contains("class_docs"));
	CHECK(prompt.contains("GDScript 2.0"));
	CHECK(prompt.contains("Always answer in French."));
}

TEST_CASE("[AI][Markdown] Emphasis, inline code and headings become BBCode") {
	// Arrange
	const String md = "# Title\nSome **bold**, *italic*, ~~gone~~ and `code [x]`.";

	// Act
	const String bb = AIChatDock::markdown_to_bbcode(md);

	// Assert
	CHECK(bb == "[b]Title[/b]\nSome [b]bold[/b], [i]italic[/i], [s]gone[/s] and [code]code [lb]x[rb][/code].");
}

TEST_CASE("[AI][Markdown] Fenced code blocks keep their text and escape brackets") {
	// Arrange
	const String md = "Run:\n```gdscript\nvar a := [1, 2]\n**not bold**\n```\nDone";

	// Act
	const String bb = AIChatDock::markdown_to_bbcode(md);

	// Assert
	CHECK(bb == "Run:\n[code]var a := [lb]1, 2[rb]\n**not bold**[/code]\nDone");
}

TEST_CASE("[AI][Markdown] Lists, snake_case and BBCode in model output are handled safely") {
	// Arrange
	const String md = "- first\n1. one\nuse my_var_name\n[color=red]x[/color] [img]res://a.png[/img]";

	// Act
	const String bb = AIChatDock::markdown_to_bbcode(md);

	// Assert
	CHECK(bb.contains(String::chr(0x2022) + " first"));
	CHECK(bb.contains("1. one"));
	CHECK(bb.contains("my_var_name"));
	CHECK_FALSE(bb.contains("[i]"));
	CHECK_FALSE(bb.contains("[color=red]"));
	CHECK_FALSE(bb.contains("[img]"));
}

TEST_CASE("[AI][Markdown] Only http and https links become clickable") {
	// Arrange
	const String md = "[docs](https://docs.godotengine.org) [bad](file:///etc/passwd)";

	// Act
	const String bb = AIChatDock::markdown_to_bbcode(md);

	// Assert
	CHECK(bb.contains("[url=https://docs.godotengine.org]docs[/url]"));
	CHECK_FALSE(bb.contains("[url=file"));
}

} // namespace TestAIAgent
