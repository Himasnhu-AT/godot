/**************************************************************************/
/*  ai_chat_dock.cpp                                                      */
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

#include "ai_chat_dock.h"

#include "../agent/ai_agent_session.h"
#include "../agent/ai_conversation.h"
#include "../agent/ai_system_prompt.h"
#include "../core/ai_credentials.h"
#include "../core/ai_ops_executor.h"
#include "../core/ai_settings.h"
#include "../providers/ai_provider.h"
#include "ai_settings_dialog.h"

#include "core/core_bind.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "editor/editor_string_names.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/foldable_container.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/option_button.h"
#include "scene/gui/panel_container.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/text_edit.h"
#include "scene/gui/texture_rect.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/style_box_flat.h"

static constexpr int TOOL_TEXT_DISPLAY_MAX = 4000;
static constexpr int APPROVAL_ARGS_DISPLAY_MAX = 1500;
static constexpr int HISTORY_MAX_ITEMS = 30;

///////////////////////////////////////////////////////////////////////////////
// Markdown to BBCode.

String AIChatDock::escape_bbcode(const String &p_text) {
	String out;
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if (c == '[') {
			out += "[lb]";
		} else if (c == ']') {
			out += "[rb]";
		} else {
			out += c;
		}
	}
	return out;
}

static bool _md_is_word_char(char32_t p_c) {
	return is_ascii_alphanumeric_char(p_c) || p_c == '_';
}

static bool _md_is_safe_url(const String &p_url) {
	if (!(p_url.begins_with("https://") || p_url.begins_with("http://"))) {
		return false;
	}
	for (int i = 0; i < p_url.length(); i++) {
		const char32_t c = p_url[i];
		if (c <= ' ' || c == '[' || c == ']') {
			return false;
		}
	}
	return true;
}

static String _md_inline(const String &p_line) {
	String out;
	// Open emphasis markers: "b", "s", "i*", "i_".
	LocalVector<String> open;
	const int n = p_line.length();
	int i = 0;
	while (i < n) {
		const char32_t c = p_line[i];
		const char32_t next = i + 1 < n ? p_line[i + 1] : 0;
		const char32_t prev = i > 0 ? p_line[i - 1] : 0;

		if (c == '\\' && next != 0 && is_punct(next)) {
			out += AIChatDock::escape_bbcode(String::chr(next));
			i += 2;
			continue;
		}

		if (c == '`') {
			int ticks = 1;
			while (i + ticks < n && p_line[i + ticks] == '`') {
				ticks++;
			}
			const String fence = String::chr('`').repeat(ticks);
			const int end = p_line.find(fence, i + ticks);
			if (end != -1) {
				out += "[code]" + AIChatDock::escape_bbcode(p_line.substr(i + ticks, end - i - ticks)) + "[/code]";
				i = end + ticks;
			} else {
				out += fence;
				i += ticks;
			}
			continue;
		}

		if ((c == '*' || c == '_' || c == '~') && next == c) {
			const String tag = c == '~' ? "s" : "b";
			const String marker = String::chr(c).repeat(2);
			if (!open.is_empty() && open[open.size() - 1] == tag) {
				out += "[/" + tag + "]";
				open.remove_at(open.size() - 1);
				i += 2;
				continue;
			}
			const char32_t after = i + 2 < n ? p_line[i + 2] : 0;
			const bool word_ok = c != '_' || !_md_is_word_char(prev);
			if (!open.has(tag) && after != 0 && after != ' ' && word_ok && p_line.find(marker, i + 2) != -1) {
				out += "[" + tag + "]";
				open.push_back(tag);
				i += 2;
				continue;
			}
			out += marker;
			i += 2;
			continue;
		}

		if (c == '*' || c == '_') {
			const String tag = String("i") + String::chr(c);
			if (!open.is_empty() && open[open.size() - 1] == tag && prev != ' ' && (c == '*' || !_md_is_word_char(next))) {
				out += "[/i]";
				open.remove_at(open.size() - 1);
				i++;
				continue;
			}
			const bool word_ok = c == '*' || !_md_is_word_char(prev);
			if (!open.has(tag) && next != 0 && next != ' ' && word_ok && p_line.find(String::chr(c), i + 1) != -1) {
				out += "[i]";
				open.push_back(tag);
				i++;
				continue;
			}
			out += c;
			i++;
			continue;
		}

		if (c == '[') {
			const int mid = p_line.find("](", i + 1);
			const int end = mid != -1 ? p_line.find(")", mid + 2) : -1;
			if (end != -1) {
				const String text = p_line.substr(i + 1, mid - i - 1);
				const String url = p_line.substr(mid + 2, end - mid - 2);
				if (!text.contains("[") && _md_is_safe_url(url)) {
					out += "[url=" + url + "]" + AIChatDock::escape_bbcode(text) + "[/url]";
					i = end + 1;
					continue;
				}
			}
		}

		out += AIChatDock::escape_bbcode(String::chr(c));
		i++;
	}
	for (int j = int(open.size()) - 1; j >= 0; j--) {
		out += "[/" + open[j].substr(0, 1) + "]";
	}
	return out;
}

String AIChatDock::markdown_to_bbcode(const String &p_markdown, const Color &p_code_bg, int p_base_font_size) {
	const Vector<String> lines = p_markdown.replace("\r\n", "\n").split("\n");
	String out;
	bool in_code = false;
	String code;

	const String code_open = p_code_bg.a > 0 ? "[bgcolor=#" + p_code_bg.to_html(true) + "][code]" : String("[code]");
	const String code_close = p_code_bg.a > 0 ? String("[/code][/bgcolor]") : String("[/code]");

	for (const String &line : lines) {
		const String trimmed = line.strip_edges(true, false);

		if (trimmed.begins_with("```")) {
			if (in_code) {
				out += code_open + escape_bbcode(code.trim_suffix("\n")) + code_close + "\n";
				code = String();
			}
			in_code = !in_code;
			continue;
		}
		if (in_code) {
			code += line + "\n";
			continue;
		}
		if (trimmed.is_empty()) {
			out += "\n";
			continue;
		}

		// Headings.
		int level = 0;
		while (level < trimmed.length() && level < 7 && trimmed[level] == '#') {
			level++;
		}
		if (level >= 1 && level <= 6 && level < trimmed.length() && trimmed[level] == ' ') {
			const String text = _md_inline(trimmed.substr(level + 1).strip_edges());
			if (p_base_font_size > 0 && level <= 2) {
				const int size = Math::round(p_base_font_size * (level == 1 ? 1.35 : 1.18));
				out += vformat("[font_size=%d][b]%s[/b][/font_size]\n", size, text);
			} else {
				out += "[b]" + text + "[/b]\n";
			}
			continue;
		}

		// Horizontal rules.
		const String compact = trimmed.strip_edges().replace(" ", "");
		if (compact.length() >= 3 && (compact == String("-").repeat(compact.length()) || compact == String("*").repeat(compact.length()) || compact == String("_").repeat(compact.length()))) {
			out += String::chr(0x2500).repeat(16) + "\n";
			continue;
		}

		// Lists.
		int indent = 0;
		for (int i = 0; i < line.length() && (line[i] == ' ' || line[i] == '\t'); i++) {
			indent += line[i] == '\t' ? 4 : 1;
		}
		const int depth = indent / 2;
		if (trimmed.length() >= 2 && (trimmed[0] == '-' || trimmed[0] == '*' || trimmed[0] == '+') && trimmed[1] == ' ') {
			out += "[indent]" + String("[indent]").repeat(depth) + String::chr(0x2022) + " " + _md_inline(trimmed.substr(2)) + String("[/indent]").repeat(depth + 1) + "\n";
			continue;
		}
		int digits = 0;
		while (digits < trimmed.length() && is_digit(trimmed[digits])) {
			digits++;
		}
		if (digits > 0 && digits + 1 < trimmed.length() && (trimmed[digits] == '.' || trimmed[digits] == ')') && trimmed[digits + 1] == ' ') {
			out += "[indent]" + String("[indent]").repeat(depth) + trimmed.substr(0, digits + 1) + " " + _md_inline(trimmed.substr(digits + 2)) + String("[/indent]").repeat(depth + 1) + "\n";
			continue;
		}

		// Quotes.
		if (trimmed.begins_with(">")) {
			out += "[indent][i]" + _md_inline(trimmed.substr(1).strip_edges()) + "[/i][/indent]\n";
			continue;
		}

		out += _md_inline(line) + "\n";
	}
	if (in_code) {
		// Unterminated fence: the block is still being streamed.
		out += code_open + escape_bbcode(code.trim_suffix("\n")) + code_close + "\n";
	}
	return out.trim_suffix("\n");
}

///////////////////////////////////////////////////////////////////////////////
// Helpers.

static Ref<Texture2D> _texture_from_base64(const String &p_media_type, const String &p_data) {
	const Vector<uint8_t> raw = CoreBind::Marshalls::get_singleton()->base64_to_raw(p_data);
	if (raw.is_empty()) {
		return Ref<Texture2D>();
	}
	Ref<Image> image;
	image.instantiate();
	Error err;
	if (p_media_type == "image/jpeg" || p_media_type == "image/jpg") {
		err = image->load_jpg_from_buffer(raw);
	} else if (p_media_type == "image/webp") {
		err = image->load_webp_from_buffer(raw);
	} else {
		err = image->load_png_from_buffer(raw);
	}
	if (err != OK || image->is_empty()) {
		return Ref<Texture2D>();
	}
	return ImageTexture::create_from_image(image);
}

static String _limit_text(const String &p_text, int p_max) {
	if (p_text.length() <= p_max) {
		return p_text;
	}
	return p_text.substr(0, p_max) + "\n" + vformat(TTR("... (%d more characters)"), p_text.length() - p_max);
}

static String _json_pretty(const Variant &p_value) {
	return JSON::stringify(p_value, "  ", false);
}

///////////////////////////////////////////////////////////////////////////////
// Toolbar.

String AIChatDock::_get_selected_provider() const {
	const int idx = provider_option->get_selected();
	if (idx < 0) {
		return selected_provider;
	}
	return provider_option->get_item_metadata(idx);
}

void AIChatDock::_update_provider_list() {
	int count = 0;
	const AIProviderPreset *presets = ai_get_provider_presets(&count);
	const bool rebuild = provider_option->get_item_count() != count;
	if (rebuild) {
		provider_option->clear();
	}
	for (int i = 0; i < count; i++) {
		const AIProviderPreset &preset = presets[i];
		String text = preset.display_name;
		const bool needs_key = ai_provider_requires_key(preset);
		if (needs_key && !AICredentials::has_api_key(preset.id)) {
			text += " " + TTR("(no key)");
		}
		if (rebuild) {
			provider_option->add_item(text);
			provider_option->set_item_metadata(i, String(preset.id));
		} else {
			provider_option->set_item_text(i, text);
		}
		String tooltip = TTR("No key needed");
		if (needs_key) {
			tooltip = vformat(TTR("Key: %s"), AICredentials::has_api_key(preset.id) ? TTR("available") : TTR("not set"));
		} else if (preset.env_var[0] != 0) {
			tooltip = vformat(TTR("Key (optional): %s"), AICredentials::has_api_key(preset.id) ? TTR("available") : TTR("not set"));
		}
		provider_option->set_item_tooltip(i, tooltip);
		if (selected_provider == preset.id) {
			provider_option->select(i);
		}
	}
	_update_empty_state();
}

void AIChatDock::_provider_selected(int p_index) {
	selected_provider = provider_option->get_item_metadata(p_index);
	EditorSettings *es = EditorSettings::get_singleton();
	if (es) {
		es->set_project_metadata("ai_assistant", "provider", selected_provider);
		const String model_setting = String(AI_SETTING_PROVIDERS_PREFIX) + selected_provider + "/model";
		model_edit->set_text(ai_get_setting(model_setting, String()));
	}
	_update_empty_state();
}

void AIChatDock::_new_chat() {
	if (session->is_running()) {
		session->stop();
	}
	_save_conversation();
	conversation.instantiate();
	session->set_conversation(conversation);
	if (AIOpsExecutor::get_singleton()) {
		// "Approve for session" lasts for one chat.
		AIOpsExecutor::get_singleton()->clear_session_grants("chat");
	}
	_clear_transcript();
	input->grab_focus();
}

void AIChatDock::_history_about_to_popup() {
	PopupMenu *popup = history_button->get_popup();
	popup->clear();
	history_ids.clear();
	const Array entries = AIConversation::list_conversations();
	const Dictionary tz = Time::get_singleton()->get_time_zone_from_system();
	const int64_t bias_sec = int64_t(tz.get("bias", 0)) * 60;
	for (int i = 0; i < entries.size() && i < HISTORY_MAX_ITEMS; i++) {
		const Dictionary e = entries[i];
		String title = e.get("title", String());
		if (title.is_empty()) {
			title = TTR("Untitled");
		}
		popup->add_item(title, i);
		const int idx = popup->get_item_index(i);
		const int64_t updated = int64_t(double(e.get("updated", 0.0))) + bias_sec;
		popup->set_item_tooltip(idx, Time::get_singleton()->get_datetime_string_from_unix_time(updated, true) + " - " + String(e.get("model", String())));
		if (String(e["id"]) == conversation->get_id()) {
			popup->set_item_icon(idx, get_editor_theme_icon(SNAME("GuiRadioChecked")));
		}
		history_ids[i] = e["id"];
	}
	if (entries.is_empty()) {
		popup->add_item(TTR("No saved conversations."));
		popup->set_item_disabled(popup->get_item_count() - 1, true);
	}
	popup->add_separator();
	popup->add_icon_item(get_editor_theme_icon(SNAME("Remove")), TTR("Delete Current Conversation"), HISTORY_DELETE_CURRENT);
	popup->set_item_disabled(popup->get_item_count() - 1, conversation->is_empty());
}

void AIChatDock::_history_id_pressed(int p_id) {
	if (session->is_running()) {
		return;
	}
	if (p_id == HISTORY_DELETE_CURRENT) {
		const String id = conversation->get_id();
		conversation.instantiate();
		session->set_conversation(conversation);
		_clear_transcript();
		AIConversation::remove(id);
		return;
	}
	const String *id = history_ids.getptr(p_id);
	if (!id || *id == conversation->get_id()) {
		return;
	}
	_save_conversation();
	Ref<AIConversation> loaded = AIConversation::load(*id);
	if (loaded.is_null()) {
		_add_notice(TTR("Could not load the conversation."), true);
		return;
	}
	conversation = loaded;
	session->set_conversation(conversation);
	if (!conversation->get_provider_id().is_empty()) {
		for (int i = 0; i < provider_option->get_item_count(); i++) {
			if (String(provider_option->get_item_metadata(i)) == conversation->get_provider_id()) {
				provider_option->select(i);
				selected_provider = conversation->get_provider_id();
				break;
			}
		}
	}
	if (!conversation->get_model().is_empty()) {
		model_edit->set_text(conversation->get_model());
	}
	_render_conversation();
}

void AIChatDock::_open_settings() {
	settings_dialog->popup_centered_clamped(Size2(640, 600) * EDSCALE, 0.8);
}

void AIChatDock::_credentials_changed() {
	_update_provider_list();
}

///////////////////////////////////////////////////////////////////////////////
// Transcript.

void AIChatDock::_clear_transcript() {
	_end_current_message();
	for (int i = transcript->get_child_count() - 1; i >= 0; i--) {
		Node *child = transcript->get_child(i);
		if (child == empty_label) {
			continue;
		}
		transcript->remove_child(child);
		child->queue_free();
	}
	tool_cards.clear();
	session_ops.clear();
	follow_output = true;
	_update_empty_state();
	status_label->set_text(String());
	status_label->hide();
}

void AIChatDock::_update_empty_state() {
	if (!empty_label) {
		return;
	}
	const bool empty = transcript->get_child_count() <= 1;
	empty_label->set_visible(empty);
	if (!empty) {
		return;
	}
	String text = TTR("Ask about your project, or ask the assistant to make changes. It can inspect the scene tree, edit nodes and write scripts. Scene edits can be undone.");
	const AIProviderPreset *preset = ai_find_provider_preset(_get_selected_provider());
	if (preset && ai_provider_requires_key(*preset) && !AICredentials::has_api_key(preset->id)) {
		text += "\n\n" + vformat(TTR("No API key for %s yet. Add one in the settings, or set the %s environment variable."), preset->display_name, preset->env_var);
	}
	empty_label->set_text(text);
}

void AIChatDock::_add_transcript_item(Control *p_item) {
	transcript->add_child(p_item);
	_update_empty_state();
}

RichTextLabel *AIChatDock::_make_rich_label(bool p_markdown) {
	RichTextLabel *rtl = memnew(RichTextLabel);
	rtl->set_use_bbcode(p_markdown);
	rtl->set_fit_content(true);
	rtl->set_selection_enabled(true);
	rtl->set_context_menu_enabled(true);
	rtl->set_h_size_flags(SIZE_EXPAND_FILL);
	rtl->set_focus_mode(FOCUS_ACCESSIBILITY);
	if (is_inside_tree()) {
		rtl->add_theme_font_override(SNAME("mono_font"), get_theme_font(SNAME("source"), EditorStringName(EditorFonts)));
		rtl->add_theme_font_size_override(SNAME("mono_font_size"), get_theme_font_size(SNAME("main_size"), EditorStringName(EditorFonts)));
		rtl->add_theme_font_override(SNAME("bold_font"), get_theme_font(SNAME("bold"), EditorStringName(EditorFonts)));
	}
	if (p_markdown) {
		rtl->connect(SNAME("meta_clicked"), callable_mp(this, &AIChatDock::_meta_clicked));
	}
	return rtl;
}

Control *AIChatDock::_add_user_bubble(const String &p_text) {
	PanelContainer *bubble = memnew(PanelContainer);
	if (is_inside_tree()) {
		Ref<StyleBoxFlat> sb;
		sb.instantiate();
		Color bg = get_theme_color(SNAME("accent_color"), EditorStringName(Editor));
		bg.a = 0.16;
		sb->set_bg_color(bg);
		sb->set_corner_radius_all(6 * EDSCALE);
		sb->set_content_margin_all(8 * EDSCALE);
		bubble->add_theme_style_override(SceneStringName(panel), sb);
	}
	RichTextLabel *label = _make_rich_label(false);
	label->add_text(p_text);
	bubble->add_child(label);
	_add_transcript_item(bubble);
	return bubble;
}

RichTextLabel *AIChatDock::_add_assistant_text(const String &p_markdown) {
	RichTextLabel *rtl = _make_rich_label(true);
	if (!p_markdown.is_empty()) {
		const Color code_bg = is_inside_tree() ? get_theme_color(SNAME("dark_color_2"), EditorStringName(Editor)) : Color();
		const int base_size = is_inside_tree() ? get_theme_font_size(SNAME("main_size"), EditorStringName(EditorFonts)) : 0;
		rtl->set_text(markdown_to_bbcode(p_markdown, code_bg, base_size));
	}
	_add_transcript_item(rtl);
	return rtl;
}

FoldableContainer *AIChatDock::_add_thinking(const String &p_text, RichTextLabel **r_label) {
	FoldableContainer *fold = memnew(FoldableContainer);
	fold->set_title(TTR("Thinking"));
	fold->set_folded(true);
	RichTextLabel *rtl = _make_rich_label(false);
	rtl->set_modulate(Color(1, 1, 1, 0.7));
	rtl->add_text(p_text);
	fold->add_child(rtl);
	_add_transcript_item(fold);
	if (r_label) {
		*r_label = rtl;
	}
	return fold;
}

AIChatDock::ToolCard *AIChatDock::_add_tool_card(const String &p_tool_id, const String &p_name, const Dictionary &p_input) {
	ToolCard card;
	card.fold = memnew(FoldableContainer);
	card.fold->set_title(p_name);
	card.fold->set_folded(true);
	card.fold->set_title_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);

	card.state_label = memnew(Label);
	card.state_label->set_text(TTR("Running..."));
	card.fold->add_title_bar_control(card.state_label);

	VBoxContainer *vb = memnew(VBoxContainer);
	card.fold->add_child(vb);

	Label *input_title = memnew(Label);
	input_title->set_text(TTR("Input"));
	input_title->set_theme_type_variation("HeaderSmall");
	vb->add_child(input_title);
	RichTextLabel *args = _make_rich_label(true);
	args->set_text("[code]" + escape_bbcode(_limit_text(_json_pretty(p_input), TOOL_TEXT_DISPLAY_MAX)) + "[/code]");
	vb->add_child(args);

	card.result_box = memnew(VBoxContainer);
	vb->add_child(card.result_box);

	_add_transcript_item(card.fold);
	tool_cards[p_tool_id] = card;
	return tool_cards.getptr(p_tool_id);
}

void AIChatDock::_set_tool_card_result(const String &p_tool_id, const Dictionary &p_result) {
	ToolCard *card = tool_cards.getptr(p_tool_id);
	if (!card) {
		return;
	}
	const bool is_error = p_result.get("is_error", false);
	const String text = p_result.get("text", String());
	const Array images = p_result.get("images", Array());

	card->state_label->set_text(is_error ? TTR("Error") : TTR("Done"));
	card->state_label->add_theme_color_override(SceneStringName(font_color), get_theme_color(is_error ? SNAME("error_color") : SNAME("success_color"), EditorStringName(Editor)));

	for (int i = card->result_box->get_child_count() - 1; i >= 0; i--) {
		Node *child = card->result_box->get_child(i);
		card->result_box->remove_child(child);
		child->queue_free();
	}
	Label *result_title = memnew(Label);
	result_title->set_text(TTR("Result"));
	result_title->set_theme_type_variation("HeaderSmall");
	card->result_box->add_child(result_title);
	if (!text.is_empty()) {
		RichTextLabel *rtl = _make_rich_label(true);
		String bbcode = "[code]" + escape_bbcode(_limit_text(text, TOOL_TEXT_DISPLAY_MAX)) + "[/code]";
		if (is_error) {
			bbcode = "[color=#" + get_theme_color(SNAME("error_color"), EditorStringName(Editor)).to_html(false) + "]" + bbcode + "[/color]";
		}
		rtl->set_text(bbcode);
		card->result_box->add_child(rtl);
	}
	for (int i = 0; i < images.size(); i++) {
		const Dictionary img = images[i];
		const Ref<Texture2D> tex = _texture_from_base64(img.get("media_type", "image/png"), img.get("data", String()));
		if (tex.is_null()) {
			continue;
		}
		TextureRect *rect = memnew(TextureRect);
		rect->set_texture(tex);
		rect->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
		rect->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
		rect->set_custom_minimum_size(Size2(0, 160 * EDSCALE));
		card->result_box->add_child(rect);
	}
	if (is_error) {
		card->fold->set_folded(false); // Errors are worth a look.
	}
}

void AIChatDock::_add_notice(const String &p_text, bool p_error) {
	RichTextLabel *rtl = _make_rich_label(false);
	rtl->push_color(get_theme_color(p_error ? SNAME("error_color") : SNAME("font_readonly_color"), EditorStringName(Editor)));
	rtl->add_text(p_text);
	rtl->pop();
	_add_transcript_item(rtl);
}

void AIChatDock::_render_conversation() {
	_clear_transcript();
	for (const AIMessage &message : conversation->get_messages()) {
		if (message.role == AIMessage::ROLE_USER) {
			const String text = message.get_text();
			if (!text.is_empty()) {
				_add_user_bubble(text);
			}
			for (const AIContentBlock &block : message.content) {
				if (block.type == AIContentBlock::TOOL_RESULT) {
					AIToolResult result;
					result.is_error = block.is_error;
					result.text = block.text;
					result.images = block.images;
					_set_tool_card_result(block.id, result.to_dict());
				}
			}
			continue;
		}
		for (const AIContentBlock &block : message.content) {
			switch (block.type) {
				case AIContentBlock::TEXT:
					if (!block.text.strip_edges().is_empty()) {
						_add_assistant_text(block.text);
					}
					break;
				case AIContentBlock::THINKING:
					if (!block.text.is_empty()) {
						_add_thinking(block.text, nullptr);
					}
					break;
				case AIContentBlock::TOOL_USE: {
					ToolCard *card = _add_tool_card(block.id, block.name, block.input);
					card->state_label->set_text(String());
				} break;
				default:
					break;
			}
		}
	}
	_update_empty_state();
}

void AIChatDock::_flush_current_text(bool p_force) {
	if (!current_text || !current_text_dirty) {
		return;
	}
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	if (!p_force && now - last_render_usec < 60000) {
		return;
	}
	last_render_usec = now;
	current_text_dirty = false;
	const Color code_bg = get_theme_color(SNAME("dark_color_2"), EditorStringName(Editor));
	const int base_size = get_theme_font_size(SNAME("main_size"), EditorStringName(EditorFonts));
	current_text->set_text(markdown_to_bbcode(current_markdown, code_bg, base_size));
}

void AIChatDock::_end_current_message() {
	_flush_current_text(true);
	current_text = nullptr;
	current_markdown = String();
	current_text_dirty = false;
	current_thinking = nullptr;
	current_thinking_label = nullptr;
}

void AIChatDock::_scroll_changed() {
	if (follow_output) {
		scroll->set_v_scroll(scroll->get_v_scroll_bar()->get_max());
	}
}

void AIChatDock::_scroll_value_changed(double p_value) {
	const ScrollBar *bar = scroll->get_v_scroll_bar();
	follow_output = p_value + bar->get_page() >= bar->get_max() - 8 * EDSCALE;
}

void AIChatDock::_meta_clicked(const Variant &p_meta) {
	const String url = p_meta;
	if (_md_is_safe_url(url)) {
		OS::get_singleton()->shell_open(url);
	}
}

///////////////////////////////////////////////////////////////////////////////
// Input.

void AIChatDock::_input_gui_input(const Ref<InputEvent> &p_event) {
	const Ref<InputEventKey> key = p_event;
	if (key.is_null() || !key->is_pressed()) {
		return;
	}
	if (key->get_keycode() != Key::ENTER && key->get_keycode() != Key::KP_ENTER) {
		return;
	}
	if (key->is_shift_pressed() || input->has_ime_text()) {
		return; // Shift+Enter inserts a new line.
	}
	input->accept_event();
	_send();
}

void AIChatDock::_input_text_changed() {
	send_button->set_disabled(input->get_text().strip_edges().is_empty());
}

void AIChatDock::_send() {
	if (session->is_running()) {
		return;
	}
	const String text = input->get_text().strip_edges();
	if (text.is_empty()) {
		return;
	}
	String error;
	const Ref<AIProvider> provider = AIProviderFactory::create_from_settings(_get_selected_provider(), model_edit->get_text().strip_edges(), &error);
	if (provider.is_null()) {
		// Keep the text so the message can be sent once the settings are fixed.
		_add_notice(AICredentials::redact(error.is_empty() ? TTR("Could not create the AI provider.") : error), true);
		return;
	}
	session->set_provider(provider);
	session->set_system_prompt(AISystemPrompt::build_for_editor());
	session->set_max_turns(ai_get_setting(AI_SETTING_MAX_TURNS, session->get_max_turns()));
	if (session->get_conversation() != conversation) {
		session->set_conversation(conversation);
	}

	_end_current_message();
	_add_user_bubble(text);
	input->clear();
	follow_output = true;
	session->send_user_message(text);
	_update_running_state();
	_update_processing();
}

void AIChatDock::_stop() {
	session->stop();
}

void AIChatDock::_update_running_state() {
	const bool running = session->is_running();
	input->set_editable(!running);
	send_button->set_visible(!running);
	send_button->set_disabled(input->get_text().strip_edges().is_empty());
	stop_button->set_visible(running);
	provider_option->set_disabled(running);
	model_edit->set_editable(!running);
	history_button->set_disabled(running);
	if (!running && is_visible_in_tree()) {
		input->grab_focus();
	}
}

void AIChatDock::_update_processing() {
	set_process_internal(is_visible_in_tree() || (session.is_valid() && session->is_running()));
}

void AIChatDock::_save_conversation() {
	if (conversation.is_valid() && !conversation->is_empty()) {
		conversation->save();
	}
}

///////////////////////////////////////////////////////////////////////////////
// Session signals.

void AIChatDock::_on_text_delta(const String &p_text) {
	if (!current_text) {
		current_thinking = nullptr;
		current_thinking_label = nullptr;
		current_text = _add_assistant_text(String());
		current_markdown = String();
	}
	current_markdown += p_text;
	current_text_dirty = true;
}

void AIChatDock::_on_thinking_delta(const String &p_text) {
	if (!current_thinking) {
		current_thinking = _add_thinking(String(), &current_thinking_label);
	}
	current_thinking_label->add_text(p_text);
}

void AIChatDock::_on_tool_requested(const Dictionary &p_info) {
	_end_current_message();
	const String id = p_info.get("id", String());
	_add_tool_card(id, p_info.get("name", String()), p_info.get("input", Dictionary()));
	session_ops[uint64_t(p_info.get("op_id", 0))] = id;
}

void AIChatDock::_on_tool_finished(const Dictionary &p_info) {
	const uint64_t op_id = p_info.get("op_id", 0);
	session_ops.erase(op_id);
	if (approval_cards.has(op_id)) {
		// The session gave up on this call (stopped): it must not run if approved later.
		// AIOpsExecutor::cancel() cannot cancel a call that waits for approval, so deny it.
		_remove_approval_card(op_id);
		if (AIOpsExecutor::get_singleton()) {
			AIOpsExecutor::get_singleton()->resolve_approval(op_id, false);
		}
	}
	_set_tool_card_result(p_info.get("id", String()), p_info.get("result", Dictionary()));
}

void AIChatDock::_on_turn_finished(const Dictionary &p_usage) {
	_end_current_message();
	_save_conversation();
}

void AIChatDock::_on_status_changed(const String &p_status) {
	String text;
	if (p_status == AI_AGENT_STATUS_STREAMING) {
		text = TTR("Generating...");
	} else if (p_status == AI_AGENT_STATUS_RUNNING_TOOLS) {
		text = TTR("Running tools...");
	} else if (p_status == AI_AGENT_STATUS_RETRYING) {
		text = TTR("The provider is busy. Retrying...");
		// The partial response is requested again: drop what was shown of it.
		if (current_text) {
			current_text->queue_free();
		}
		if (current_thinking) {
			current_thinking->queue_free();
		}
		current_text = nullptr;
		current_thinking = nullptr;
		current_thinking_label = nullptr;
		current_markdown = String();
		current_text_dirty = false;
	} else {
		const Dictionary usage = conversation.is_valid() ? conversation->get_usage() : Dictionary();
		if (usage.has("input_tokens") || usage.has("output_tokens")) {
			text = vformat(TTR("Tokens: %s in, %s out"), String::num_int64(usage.get("input_tokens", 0)), String::num_int64(usage.get("output_tokens", 0)));
		}
	}
	status_label->set_text(text);
	status_label->set_visible(!text.is_empty());
}

void AIChatDock::_on_error(const String &p_message) {
	_end_current_message();
	_add_notice(p_message, true);
}

void AIChatDock::_on_finished(const String &p_reason) {
	_end_current_message();
	if (p_reason == AI_AGENT_STOP_USER) {
		_add_notice(TTR("Stopped."), false);
	} else if (p_reason == AI_AGENT_STOP_MAX_TOKENS) {
		_add_notice(vformat(TTR("The response was cut off at the output token limit (%s)."), AI_SETTING_MAX_TOKENS), false);
	}
	session_ops.clear();
	_save_conversation();
	_update_running_state();
	_update_processing();
}

///////////////////////////////////////////////////////////////////////////////
// Approvals.

void AIChatDock::_on_approval_requested(uint64_t p_op_id, const Dictionary &p_info) {
	const String origin = p_info.get("origin", String());
	const String tool = p_info.get("tool", String());
	const String risk = p_info.get("risk", String());
	String who;
	if (origin == "chat") {
		who = TTR("Assistant");
	} else if (origin.begins_with("mcp")) {
		who = TTR("External agent (MCP)");
	} else {
		who = origin;
	}
	String risk_text;
	if (risk == "write_fs") {
		risk_text = TTR("Writes files in the project. This cannot be undone from the editor.");
	} else if (risk == "execute") {
		risk_text = TTR("Runs code or external programs.");
	} else if (risk == "destructive") {
		risk_text = TTR("Deletes data.");
	} else if (risk == "edit_undoable") {
		risk_text = TTR("Edits the scene. This can be undone.");
	} else if (risk == "runtime") {
		risk_text = TTR("Acts on the running game only (input, live values). Nothing in the project changes.");
	} else {
		risk_text = TTR("Reads data only.");
	}

	PanelContainer *card = memnew(PanelContainer);
	Ref<StyleBoxFlat> sb;
	sb.instantiate();
	sb->set_bg_color(get_theme_color(SNAME("dark_color_2"), EditorStringName(Editor)));
	sb->set_border_color(get_theme_color(SNAME("warning_color"), EditorStringName(Editor)));
	sb->set_border_width_all(MAX(1, int(EDSCALE)));
	sb->set_corner_radius_all(4 * EDSCALE);
	sb->set_content_margin_all(8 * EDSCALE);
	card->add_theme_style_override(SceneStringName(panel), sb);

	VBoxContainer *vb = memnew(VBoxContainer);
	card->add_child(vb);

	Label *title = memnew(Label);
	title->set_text(vformat(TTR("%s wants to run \"%s\""), who, tool));
	title->set_theme_type_variation("HeaderSmall");
	title->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	vb->add_child(title);

	Label *risk_label = memnew(Label);
	risk_label->set_text(risk_text);
	risk_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	risk_label->add_theme_color_override(SceneStringName(font_color), get_theme_color(risk == "edit_undoable" || risk == "read" || risk == "runtime" ? SNAME("font_readonly_color") : SNAME("warning_color"), EditorStringName(Editor)));
	vb->add_child(risk_label);

	const Dictionary args = p_info.get("args", Dictionary());
	if (!args.is_empty()) {
		RichTextLabel *args_label = _make_rich_label(true);
		args_label->set_text("[code]" + escape_bbcode(_limit_text(_json_pretty(args), APPROVAL_ARGS_DISPLAY_MAX)) + "[/code]");
		vb->add_child(args_label);
	}

	HBoxContainer *buttons = memnew(HBoxContainer);
	buttons->set_alignment(BoxContainer::ALIGNMENT_END);
	vb->add_child(buttons);

	Button *approve = memnew(Button);
	approve->set_text(TTR("Approve"));
	approve->connect(SceneStringName(pressed), callable_mp(this, &AIChatDock::_resolve_approval).bind(p_op_id, true, false));
	buttons->add_child(approve);

	Button *approve_session = memnew(Button);
	approve_session->set_text(TTR("Approve for Session"));
	approve_session->set_tooltip_text(vformat(TTR("Allow \"%s\" without asking again until the editor is restarted."), tool));
	approve_session->connect(SceneStringName(pressed), callable_mp(this, &AIChatDock::_resolve_approval).bind(p_op_id, true, true));
	buttons->add_child(approve_session);

	Button *deny = memnew(Button);
	deny->set_text(TTR("Deny"));
	deny->connect(SceneStringName(pressed), callable_mp(this, &AIChatDock::_resolve_approval).bind(p_op_id, false, false));
	buttons->add_child(deny);

	approvals_box->add_child(card);
	approvals_box->show();
	approval_cards[p_op_id] = card;

	const String *tool_id = session_ops.getptr(p_op_id);
	if (tool_id) {
		ToolCard *tool_card = tool_cards.getptr(*tool_id);
		if (tool_card) {
			tool_card->state_label->set_text(TTR("Awaiting approval"));
		}
	}
	if (!is_visible_in_tree()) {
		make_visible();
	}
}

void AIChatDock::_resolve_approval(uint64_t p_op_id, bool p_approved, bool p_remember) {
	if (!approval_cards.has(p_op_id)) {
		return;
	}
	_remove_approval_card(p_op_id);
	const String *tool_id = session_ops.getptr(p_op_id);
	if (tool_id && p_approved) {
		ToolCard *tool_card = tool_cards.getptr(*tool_id);
		if (tool_card) {
			tool_card->state_label->set_text(TTR("Running..."));
		}
	}
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	if (executor) {
		executor->resolve_approval(p_op_id, p_approved, p_remember);
	}
}

void AIChatDock::_on_op_finished(uint64_t p_op_id, const Dictionary &p_result) {
	_remove_approval_card(p_op_id); // Timed out, or answered elsewhere.
}

void AIChatDock::_remove_approval_card(uint64_t p_op_id) {
	Control **card = approval_cards.getptr(p_op_id);
	if (!card) {
		return;
	}
	(*card)->queue_free();
	approval_cards.erase(p_op_id);
	approvals_box->set_visible(!approval_cards.is_empty());
}

///////////////////////////////////////////////////////////////////////////////

void AIChatDock::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			EditorSettings *es = EditorSettings::get_singleton();
			if (selected_provider.is_empty() && es) {
				const String fallback = ai_get_setting(AI_SETTING_DEFAULT_PROVIDER, "anthropic");
				selected_provider = es->get_project_metadata("ai_assistant", "provider", fallback);
				if (!ai_find_provider_preset(selected_provider)) {
					selected_provider = "anthropic";
				}
				const String model_setting = String(AI_SETTING_PROVIDERS_PREFIX) + selected_provider + "/model";
				model_edit->set_text(ai_get_setting(model_setting, String()));
			}
			_update_provider_list();
			_update_processing();
		} break;

		case NOTIFICATION_THEME_CHANGED: {
			new_chat_button->set_button_icon(get_editor_theme_icon(SNAME("Add")));
			history_button->set_button_icon(get_editor_theme_icon(SNAME("History")));
			settings_button->set_button_icon(get_editor_theme_icon(SNAME("Tools")));
			send_button->set_button_icon(get_editor_theme_icon(SNAME("ArrowUp")));
			stop_button->set_button_icon(get_editor_theme_icon(SNAME("Stop")));
			const Color dim = get_theme_color(SNAME("font_readonly_color"), EditorStringName(Editor));
			empty_label->add_theme_color_override(SceneStringName(font_color), dim);
			hint_label->add_theme_color_override(SceneStringName(font_color), dim);
			status_label->add_theme_color_override(SceneStringName(font_color), dim);
			transcript->add_theme_constant_override("separation", 8 * EDSCALE);
		} break;

		case NOTIFICATION_VISIBILITY_CHANGED: {
			_update_processing();
		} break;

		case NOTIFICATION_INTERNAL_PROCESS: {
			session->process();
			_flush_current_text(false);
			if (!session->is_running() && !is_visible_in_tree()) {
				set_process_internal(false);
			}
		} break;

		case EditorSettings::NOTIFICATION_EDITOR_SETTINGS_CHANGED: {
			EditorSettings *es = EditorSettings::get_singleton();
			const String model_setting = String(AI_SETTING_PROVIDERS_PREFIX) + _get_selected_provider() + "/model";
			if (es && es->check_changed_settings_in_group(model_setting) && !session->is_running()) {
				model_edit->set_text(ai_get_setting(model_setting, String()));
			}
		} break;
	}
}

AIChatDock::AIChatDock() {
	set_name("AI");
	set_title(TTRC("AI Assistant"));
	set_layout_key("AIAssistant");
	set_default_slot(DOCK_SLOT_RIGHT_UL);

	VBoxContainer *main_vb = memnew(VBoxContainer);
	add_child(main_vb);

	// Toolbar.
	HBoxContainer *toolbar = memnew(HBoxContainer);
	main_vb->add_child(toolbar);

	provider_option = memnew(OptionButton);
	provider_option->set_h_size_flags(SIZE_EXPAND_FILL);
	provider_option->set_stretch_ratio(1.2);
	provider_option->set_clip_text(true);
	provider_option->set_fit_to_longest_item(false);
	provider_option->set_tooltip_text(TTRC("AI provider"));
	provider_option->set_accessibility_name(TTRC("AI provider"));
	provider_option->connect(SceneStringName(item_selected), callable_mp(this, &AIChatDock::_provider_selected));
	provider_option->get_popup()->connect("about_to_popup", callable_mp(this, &AIChatDock::_update_provider_list));
	toolbar->add_child(provider_option);

	model_edit = memnew(LineEdit);
	model_edit->set_h_size_flags(SIZE_EXPAND_FILL);
	model_edit->set_placeholder(TTRC("Model"));
	model_edit->set_tooltip_text(TTRC("Model id for this chat. The default comes from the AI settings."));
	model_edit->set_accessibility_name(TTRC("Model"));
	toolbar->add_child(model_edit);

	new_chat_button = memnew(Button);
	new_chat_button->set_flat(true);
	new_chat_button->set_tooltip_text(TTRC("New Chat"));
	new_chat_button->set_accessibility_name(TTRC("New Chat"));
	new_chat_button->connect(SceneStringName(pressed), callable_mp(this, &AIChatDock::_new_chat));
	toolbar->add_child(new_chat_button);

	history_button = memnew(MenuButton);
	history_button->set_flat(true);
	history_button->set_tooltip_text(TTRC("Chat History"));
	history_button->set_accessibility_name(TTRC("Chat History"));
	history_button->get_popup()->connect("about_to_popup", callable_mp(this, &AIChatDock::_history_about_to_popup));
	history_button->get_popup()->connect(SceneStringName(id_pressed), callable_mp(this, &AIChatDock::_history_id_pressed));
	toolbar->add_child(history_button);

	settings_button = memnew(Button);
	settings_button->set_flat(true);
	settings_button->set_tooltip_text(TTRC("AI Settings"));
	settings_button->set_accessibility_name(TTRC("AI Settings"));
	settings_button->connect(SceneStringName(pressed), callable_mp(this, &AIChatDock::_open_settings));
	toolbar->add_child(settings_button);

	// Transcript.
	scroll = memnew(ScrollContainer);
	scroll->set_v_size_flags(SIZE_EXPAND_FILL);
	scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	scroll->get_v_scroll_bar()->connect(CoreStringName(changed), callable_mp(this, &AIChatDock::_scroll_changed));
	scroll->get_v_scroll_bar()->connect(SceneStringName(value_changed), callable_mp(this, &AIChatDock::_scroll_value_changed));
	main_vb->add_child(scroll);

	transcript = memnew(VBoxContainer);
	transcript->set_h_size_flags(SIZE_EXPAND_FILL);
	scroll->add_child(transcript);

	empty_label = memnew(Label);
	empty_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	empty_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_label->set_h_size_flags(SIZE_EXPAND_FILL);
	empty_label->set_custom_minimum_size(Size2(100 * EDSCALE, 0));
	transcript->add_child(empty_label);

	// Pending approvals, from the chat and from external agents.
	approvals_box = memnew(VBoxContainer);
	approvals_box->hide();
	main_vb->add_child(approvals_box);

	status_label = memnew(Label);
	status_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	status_label->hide();
	main_vb->add_child(status_label);

	// Input.
	HBoxContainer *input_hb = memnew(HBoxContainer);
	main_vb->add_child(input_hb);

	input = memnew(TextEdit);
	input->set_h_size_flags(SIZE_EXPAND_FILL);
	input->set_custom_minimum_size(Size2(0, 64 * EDSCALE));
	input->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	input->set_placeholder(TTRC("Ask the assistant..."));
	input->set_accessibility_name(TTRC("Message"));
	input->connect(SceneStringName(gui_input), callable_mp(this, &AIChatDock::_input_gui_input));
	input->connect(SceneStringName(text_changed), callable_mp(this, &AIChatDock::_input_text_changed));
	input_hb->add_child(input);

	VBoxContainer *input_buttons = memnew(VBoxContainer);
	input_hb->add_child(input_buttons);

	send_button = memnew(Button);
	send_button->set_tooltip_text(TTRC("Send (Enter)"));
	send_button->set_accessibility_name(TTRC("Send"));
	send_button->set_disabled(true);
	send_button->connect(SceneStringName(pressed), callable_mp(this, &AIChatDock::_send));
	input_buttons->add_child(send_button);

	stop_button = memnew(Button);
	stop_button->set_tooltip_text(TTRC("Stop"));
	stop_button->set_accessibility_name(TTRC("Stop"));
	stop_button->hide();
	stop_button->connect(SceneStringName(pressed), callable_mp(this, &AIChatDock::_stop));
	input_buttons->add_child(stop_button);

	hint_label = memnew(Label);
	hint_label->set_text(TTRC("Enter to send, Shift+Enter for a new line."));
	hint_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	main_vb->add_child(hint_label);

	settings_dialog = memnew(AISettingsDialog);
	settings_dialog->connect("credentials_changed", callable_mp(this, &AIChatDock::_credentials_changed));
	add_child(settings_dialog);

	// Agent.
	conversation.instantiate();
	session.instantiate();
	session->set_conversation(conversation);
	session->connect("text_delta", callable_mp(this, &AIChatDock::_on_text_delta));
	session->connect("thinking_delta", callable_mp(this, &AIChatDock::_on_thinking_delta));
	session->connect("tool_requested", callable_mp(this, &AIChatDock::_on_tool_requested));
	session->connect("tool_finished", callable_mp(this, &AIChatDock::_on_tool_finished));
	session->connect("turn_finished", callable_mp(this, &AIChatDock::_on_turn_finished));
	session->connect("status_changed", callable_mp(this, &AIChatDock::_on_status_changed));
	session->connect("error", callable_mp(this, &AIChatDock::_on_error));
	session->connect("finished", callable_mp(this, &AIChatDock::_on_finished));

	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();
	if (executor) {
		executor->connect("approval_requested", callable_mp(this, &AIChatDock::_on_approval_requested));
		executor->connect("op_finished", callable_mp(this, &AIChatDock::_on_op_finished));
	}
}

AIChatDock::~AIChatDock() {
	if (session.is_valid() && session->is_running()) {
		session->stop();
	}
	_save_conversation();
}
