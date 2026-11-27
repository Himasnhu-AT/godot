/**************************************************************************/
/*  ai_chat_dock.h                                                        */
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

// Owned by W5. The in-editor agent chat dock.

#include "core/templates/hash_map.h"
#include "editor/docks/editor_dock.h"

class AIAgentSession;
class AIConversation;
class AISettingsDialog;
class Button;
class FoldableContainer;
class Label;
class LineEdit;
class MenuButton;
class OptionButton;
class PanelContainer;
class RichTextLabel;
class ScrollContainer;
class TextEdit;
class VBoxContainer;
struct AIMessage;

class AIChatDock : public EditorDock {
	GDCLASS(AIChatDock, EditorDock);

	enum HistoryMenu {
		HISTORY_DELETE_CURRENT = 100000,
	};

	struct ToolCard {
		FoldableContainer *fold = nullptr;
		Label *state_label = nullptr;
		VBoxContainer *result_box = nullptr;
	};

	OptionButton *provider_option = nullptr;
	LineEdit *model_edit = nullptr;
	Button *new_chat_button = nullptr;
	MenuButton *history_button = nullptr;
	Button *settings_button = nullptr;

	ScrollContainer *scroll = nullptr;
	VBoxContainer *transcript = nullptr;
	Label *empty_label = nullptr;
	VBoxContainer *approvals_box = nullptr;
	Label *status_label = nullptr;
	TextEdit *input = nullptr;
	Button *send_button = nullptr;
	Button *stop_button = nullptr;
	Label *hint_label = nullptr;
	AISettingsDialog *settings_dialog = nullptr;

	Ref<AIAgentSession> session;
	Ref<AIConversation> conversation;

	// The response being streamed.
	RichTextLabel *current_text = nullptr;
	String current_markdown;
	bool current_text_dirty = false;
	uint64_t last_render_usec = 0;
	FoldableContainer *current_thinking = nullptr;
	RichTextLabel *current_thinking_label = nullptr;

	HashMap<String, ToolCard> tool_cards; // By tool_use id.
	HashMap<uint64_t, Control *> approval_cards; // By executor op id.
	HashMap<uint64_t, String> session_ops; // Op id -> tool_use id, for the chat's own unfinished tool calls.
	HashMap<int, String> history_ids; // History popup item id -> conversation id.

	bool follow_output = true;
	String selected_provider;

	// Toolbar.
	void _update_provider_list();
	void _provider_selected(int p_index);
	String _get_selected_provider() const;
	void _new_chat();
	void _history_about_to_popup();
	void _history_id_pressed(int p_id);
	void _open_settings();
	void _credentials_changed();

	// Transcript.
	void _clear_transcript();
	void _update_empty_state();
	void _add_transcript_item(Control *p_item);
	Control *_add_user_bubble(const String &p_text);
	RichTextLabel *_make_rich_label(bool p_markdown);
	RichTextLabel *_add_assistant_text(const String &p_markdown);
	FoldableContainer *_add_thinking(const String &p_text, RichTextLabel **r_label);
	ToolCard *_add_tool_card(const String &p_tool_id, const String &p_name, const Dictionary &p_input);
	void _set_tool_card_result(const String &p_tool_id, const Dictionary &p_result);
	void _add_notice(const String &p_text, bool p_error);
	void _render_conversation();
	void _flush_current_text(bool p_force);
	void _end_current_message();
	void _scroll_changed();
	void _scroll_value_changed(double p_value);
	void _meta_clicked(const Variant &p_meta);

	// Input.
	void _input_gui_input(const Ref<InputEvent> &p_event);
	void _input_text_changed();
	void _send();
	void _stop();
	void _update_running_state();
	void _update_processing();
	void _save_conversation();

	// Session signals.
	void _on_text_delta(const String &p_text);
	void _on_thinking_delta(const String &p_text);
	void _on_tool_requested(const Dictionary &p_info);
	void _on_tool_finished(const Dictionary &p_info);
	void _on_turn_finished(const Dictionary &p_usage);
	void _on_status_changed(const String &p_status);
	void _on_error(const String &p_message);
	void _on_finished(const String &p_reason);

	// Approvals (every origin: the chat and external MCP agents).
	void _on_approval_requested(uint64_t p_op_id, const Dictionary &p_info);
	void _on_op_finished(uint64_t p_op_id, const Dictionary &p_result);
	void _resolve_approval(uint64_t p_op_id, bool p_approved, bool p_remember);
	void _remove_approval_card(uint64_t p_op_id);

protected:
	void _notification(int p_what);

public:
	// Lightweight Markdown to BBCode: headings, bold, italics, strikethrough, inline code, fenced code blocks,
	// lists, quotes, rules and links. Everything else is escaped, so model output cannot inject BBCode.
	static String markdown_to_bbcode(const String &p_markdown, const Color &p_code_bg = Color(0, 0, 0, 0), int p_base_font_size = 0);
	static String escape_bbcode(const String &p_text);

	AIChatDock();
	~AIChatDock();
};
