/**************************************************************************/
/*  ai_settings_dialog.cpp                                                */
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

#include "ai_settings_dialog.h"

#include "../core/ai_credentials.h"
#include "../core/ai_settings.h"
#include "../mcp/mcp_client_manager.h"
#include "../mcp/mcp_server.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "editor/editor_string_names.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/check_box.h"
#include "scene/gui/foldable_container.h"
#include "scene/gui/grid_container.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/separator.h"
#include "scene/gui/spin_box.h"
#include "scene/gui/texture_rect.h"
#include "servers/display/display_server.h"

enum {
	COPY_URL,
	COPY_TOKEN,
	COPY_COMMAND,
};

static Label *_make_hint(const String &p_text) {
	Label *l = memnew(Label);
	l->set_text(p_text);
	l->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	l->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	l->set_custom_minimum_size(Size2(100 * EDSCALE, 0));
	l->set_modulate(Color(1, 1, 1, 0.75));
	return l;
}

static Label *_make_header(const String &p_text) {
	Label *l = memnew(Label);
	l->set_text(p_text);
	l->set_theme_type_variation("HeaderSmall");
	return l;
}

void AISettingsDialog::_bind_methods() {
	ADD_SIGNAL(MethodInfo("credentials_changed"));
}

void AISettingsDialog::_set_editor_setting(const String &p_name, const Variant &p_value) {
	EditorSettings *es = EditorSettings::get_singleton();
	ERR_FAIL_NULL(es);
	if (ai_get_setting(p_name) == p_value) {
		return;
	}
	es->set_setting(p_name, p_value);
	es->notify_changes();
	EditorSettings::save();
}

void AISettingsDialog::_build_provider_rows() {
	int count = 0;
	const AIProviderPreset *presets = ai_get_provider_presets(&count);
	for (int i = 0; i < count; i++) {
		const AIProviderPreset &preset = presets[i];
		ProviderRow row;
		row.id = preset.id;

		FoldableContainer *fold = memnew(FoldableContainer);
		fold->set_title(preset.display_name);
		fold->set_folded(true);
		providers_box->add_child(fold);

		row.key_status = memnew(Label);
		fold->add_title_bar_control(row.key_status);

		VBoxContainer *vb = memnew(VBoxContainer);
		fold->add_child(vb);

		GridContainer *grid = memnew(GridContainer);
		grid->set_columns(2);
		vb->add_child(grid);

		if (preset.env_var[0] != 0) {
			Label *key_label = memnew(Label);
			key_label->set_text(TTRC("API Key"));
			grid->add_child(key_label);

			HBoxContainer *key_hb = memnew(HBoxContainer);
			key_hb->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			grid->add_child(key_hb);

			row.key_edit = memnew(LineEdit);
			row.key_edit->set_secret(true);
			row.key_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			row.key_edit->set_placeholder(TTRC("Paste a new key"));
			row.key_edit->set_accessibility_name(vformat(TTR("API key for %s"), preset.display_name));
			row.key_edit->connect(SceneStringName(text_changed), callable_mp(this, &AISettingsDialog::_key_text_changed).bind(i));
			row.key_edit->connect(SceneStringName(text_submitted), callable_mp(this, &AISettingsDialog::_key_submitted).bind(i));
			key_hb->add_child(row.key_edit);

			row.save_button = memnew(Button);
			row.save_button->set_text(TTRC("Save"));
			row.save_button->set_disabled(true);
			row.save_button->connect(SceneStringName(pressed), callable_mp(this, &AISettingsDialog::_save_key).bind(i));
			key_hb->add_child(row.save_button);

			row.clear_button = memnew(Button);
			row.clear_button->set_text(TTRC("Clear"));
			row.clear_button->set_tooltip_text(TTRC("Remove the saved key. A key set in an environment variable is not affected."));
			row.clear_button->connect(SceneStringName(pressed), callable_mp(this, &AISettingsDialog::_clear_key).bind(i));
			key_hb->add_child(row.clear_button);
		}

		Label *model_label = memnew(Label);
		model_label->set_text(TTRC("Model"));
		grid->add_child(model_label);
		row.model_edit = memnew(LineEdit);
		row.model_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		row.model_edit->set_placeholder(preset.default_model);
		row.model_edit->set_accessibility_name(vformat(TTR("Model for %s"), preset.display_name));
		row.model_edit->connect(SceneStringName(text_submitted), callable_mp(this, &AISettingsDialog::_provider_field_submitted).bind(i));
		row.model_edit->connect(SceneStringName(focus_exited), callable_mp(this, &AISettingsDialog::_provider_field_changed).bind(i));
		grid->add_child(row.model_edit);

		Label *url_label = memnew(Label);
		url_label->set_text(TTRC("Base URL"));
		grid->add_child(url_label);
		row.base_url_edit = memnew(LineEdit);
		row.base_url_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		row.base_url_edit->set_placeholder(preset.base_url);
		row.base_url_edit->set_accessibility_name(vformat(TTR("Base URL for %s"), preset.display_name));
		row.base_url_edit->connect(SceneStringName(text_submitted), callable_mp(this, &AISettingsDialog::_provider_field_submitted).bind(i));
		row.base_url_edit->connect(SceneStringName(focus_exited), callable_mp(this, &AISettingsDialog::_provider_field_changed).bind(i));
		grid->add_child(row.base_url_edit);

		if (preset.env_var[0] != 0) {
			String env_hint = vformat(TTR("The environment variable %s takes precedence over a saved key."), preset.env_var);
			if (String(preset.id) == "gemini") {
				env_hint = TTR("The environment variables GEMINI_API_KEY and GOOGLE_API_KEY take precedence over a saved key.");
			}
			vb->add_child(_make_hint(env_hint));
		}

		provider_rows.push_back(row);
	}
}

void AISettingsDialog::_update_key_status(int p_row) {
	ERR_FAIL_INDEX(p_row, provider_rows.size());
	ProviderRow &row = provider_rows.write[p_row];
	const AIProviderPreset *preset = ai_find_provider_preset(row.id);
	ERR_FAIL_NULL(preset);
	const String source = AICredentials::get_key_source(row.id);
	String text;
	StringName color = SNAME("warning_color");
	if (preset->env_var[0] == 0) {
		text = TTR("No key needed");
		color = SNAME("font_readonly_color");
	} else if (source.is_empty() && !ai_provider_requires_key(*preset)) {
		text = TTR("No key (optional)");
		color = SNAME("font_readonly_color");
	} else if (source.begins_with("env:")) {
		text = vformat(TTR("From env: %s"), source.substr(4));
		color = SNAME("success_color");
	} else if (source == "file") {
		text = TTR("Saved");
		color = SNAME("success_color");
	} else {
		text = TTR("Not set");
	}
	row.key_status->set_text(text);
	if (is_inside_tree()) {
		row.key_status->add_theme_color_override(SceneStringName(font_color), get_theme_color(color, EditorStringName(Editor)));
	}
	if (row.clear_button) {
		row.clear_button->set_disabled(source.is_empty());
	}
	if (row.save_button && row.key_edit) {
		row.save_button->set_disabled(row.key_edit->get_text().strip_edges().is_empty());
	}
}

void AISettingsDialog::_key_text_changed(const String &p_text, int p_row) {
	ERR_FAIL_INDEX(p_row, provider_rows.size());
	provider_rows[p_row].save_button->set_disabled(p_text.strip_edges().is_empty());
}

void AISettingsDialog::_key_submitted(const String &p_text, int p_row) {
	_save_key(p_row);
}

void AISettingsDialog::_save_key(int p_row) {
	ERR_FAIL_INDEX(p_row, provider_rows.size());
	ProviderRow &row = provider_rows.write[p_row];
	const String key = row.key_edit->get_text().strip_edges();
	if (key.is_empty()) {
		return;
	}
	const Error err = AICredentials::set_api_key(row.id, key);
	row.key_edit->clear(); // Never keep the key in the UI.
	_update_key_status(p_row);
	if (err != OK) {
		row.key_status->set_text(TTR("Could not save the key."));
		row.key_status->add_theme_color_override(SceneStringName(font_color), get_theme_color(SNAME("error_color"), EditorStringName(Editor)));
		return;
	}
	emit_signal(SNAME("credentials_changed"));
}

void AISettingsDialog::_clear_key(int p_row) {
	ERR_FAIL_INDEX(p_row, provider_rows.size());
	AICredentials::set_api_key(provider_rows[p_row].id, String());
	_update_key_status(p_row);
	emit_signal(SNAME("credentials_changed"));
}

void AISettingsDialog::_provider_field_changed(int p_row) {
	ERR_FAIL_INDEX(p_row, provider_rows.size());
	if (updating) {
		return;
	}
	const ProviderRow &row = provider_rows[p_row];
	const String prefix = String(AI_SETTING_PROVIDERS_PREFIX) + row.id + "/";
	_set_editor_setting(prefix + "model", row.model_edit->get_text().strip_edges());
	_set_editor_setting(prefix + "base_url", row.base_url_edit->get_text().strip_edges());
}

void AISettingsDialog::_provider_field_submitted(const String &p_text, int p_row) {
	_provider_field_changed(p_row);
}

void AISettingsDialog::_mcp_enabled_toggled(bool p_enabled) {
	if (updating) {
		return;
	}
	_set_editor_setting(AI_SETTING_MCP_SERVER_ENABLED, p_enabled);
	_update_mcp_server_info();
}

void AISettingsDialog::_mcp_port_changed(double p_value) {
	if (updating) {
		return;
	}
	_set_editor_setting(AI_SETTING_MCP_SERVER_PORT, int(p_value));
	_update_mcp_server_info();
}

void AISettingsDialog::_update_mcp_server_info() {
	mcp_url = String();
	mcp_token = String();
	mcp_command = String();
	MCPServer *server = MCPServer::get_singleton();
	const bool running = server && server->is_running();
	if (!server) {
		mcp_state_label->set_text(TTR("The MCP server is not available in this editor."));
	} else if (!running) {
		mcp_state_label->set_text(mcp_enabled_check->is_pressed() ? TTR("Not running. Check the Output panel for errors.") : TTR("Stopped."));
	} else {
		Dictionary info;
		if (server->has_method("get_connection_info")) {
			info = server->call("get_connection_info");
		}
		mcp_url = info.get("url", server->get_url());
		mcp_token = info.get("token", server->get_token());
		mcp_command = info.get("claude_code_command", String());
		if (mcp_command.is_empty()) {
			mcp_command = vformat("claude mcp add --transport http godot %s --header \"Authorization: Bearer %s\"", mcp_url, mcp_token);
		}
		mcp_state_label->set_text(vformat(TTR("Listening on port %d."), server->get_port()));
	}
	mcp_url_edit->set_text(mcp_url);
	// The token is never put in a widget: show a fixed mask, copy the real value.
	mcp_token_edit->set_text(mcp_token.is_empty() ? String() : String::chr(0x2022).repeat(12));
	mcp_command_edit->set_text(mcp_token.is_empty() ? mcp_command : mcp_command.replace(mcp_token, "<token>"));
	mcp_copy_url->set_disabled(mcp_url.is_empty());
	mcp_copy_token->set_disabled(mcp_token.is_empty());
	mcp_copy_command->set_disabled(mcp_command.is_empty());
	mcp_info_box->set_modulate(running ? Color(1, 1, 1) : Color(1, 1, 1, 0.5));
}

void AISettingsDialog::_copy_to_clipboard(int p_what) {
	String text;
	switch (p_what) {
		case COPY_URL:
			text = mcp_url;
			break;
		case COPY_TOKEN:
			text = mcp_token;
			break;
		case COPY_COMMAND:
			text = mcp_command;
			break;
	}
	if (!text.is_empty()) {
		DisplayServer::get_singleton()->clipboard_set(text);
	}
}

void AISettingsDialog::_update_mcp_client_status() {
	for (int i = mcp_status_box->get_child_count() - 1; i >= 0; i--) {
		Node *child = mcp_status_box->get_child(i);
		mcp_status_box->remove_child(child);
		memdelete(child);
	}
	MCPClientManager *clients = MCPClientManager::get_singleton();
	mcp_config_path_edit->set_text(clients ? clients->get_config_path() : String());
	mcp_open_config->set_disabled(!clients);
	mcp_reload->set_disabled(!clients);
	const Array status = clients ? clients->get_status() : Array();
	if (status.is_empty()) {
		mcp_status_box->add_child(_make_hint(TTR("No MCP servers configured.")));
		return;
	}
	for (int i = 0; i < status.size(); i++) {
		const Dictionary s = status[i];
		const String state = s.get("state", "");
		HBoxContainer *hb = memnew(HBoxContainer);
		mcp_status_box->add_child(hb);
		TextureRect *icon = memnew(TextureRect);
		icon->set_stretch_mode(TextureRect::STRETCH_KEEP_CENTERED);
		icon->set_texture(get_editor_theme_icon(state == "ready" ? SNAME("StatusSuccess") : (state == "error" ? SNAME("StatusError") : SNAME("StatusWarning"))));
		hb->add_child(icon);
		Label *l = memnew(Label);
		String text = vformat("%s (%s): %s", String(s.get("name", "")), String(s.get("transport", "")), state);
		if (state == "ready") {
			const int tool_count = s.get("tool_count", 0);
			text += " - " + vformat(TTRN("%d tool", "%d tools", tool_count), tool_count);
		}
		const String error = s.get("error", "");
		if (!error.is_empty()) {
			text += " - " + AICredentials::redact(error);
		}
		l->set_text(text);
		l->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
		l->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		hb->add_child(l);
	}
}

void AISettingsDialog::_open_mcp_config() {
	MCPClientManager *clients = MCPClientManager::get_singleton();
	ERR_FAIL_NULL(clients);
	const String path = clients->get_config_path();
	if (!FileAccess::exists(path)) {
		DirAccess::make_dir_recursive_absolute(path.get_base_dir());
		Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
		ERR_FAIL_COND_MSG(f.is_null(), "Could not create the MCP servers file.");
		f->store_string("{\n\t\"mcpServers\": {}\n}\n");
	}
	OS::get_singleton()->shell_open(path);
}

void AISettingsDialog::_reload_mcp_clients() {
	MCPClientManager *clients = MCPClientManager::get_singleton();
	ERR_FAIL_NULL(clients);
	clients->reload();
	_update_mcp_client_status();
}

void AISettingsDialog::refresh() {
	updating = true;
	EditorSettings *es = EditorSettings::get_singleton();
	for (int i = 0; i < provider_rows.size(); i++) {
		const ProviderRow &row = provider_rows[i];
		const String prefix = String(AI_SETTING_PROVIDERS_PREFIX) + row.id + "/";
		if (es && es->has_setting(prefix + "model")) {
			row.model_edit->set_text(ai_get_setting(prefix + "model", String()));
			row.base_url_edit->set_text(ai_get_setting(prefix + "base_url", String()));
		}
		if (row.key_edit) {
			row.key_edit->clear();
		}
		_update_key_status(i);
	}
	if (es && es->has_setting(AI_SETTING_MCP_SERVER_ENABLED)) {
		mcp_enabled_check->set_pressed(ai_get_setting(AI_SETTING_MCP_SERVER_ENABLED, false));
		mcp_port_spin->set_value(ai_get_setting(AI_SETTING_MCP_SERVER_PORT, AI_MCP_DEFAULT_PORT));
	}
	updating = false;
	_update_mcp_server_info();
	_update_mcp_client_status();
}

void AISettingsDialog::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_VISIBILITY_CHANGED: {
			if (is_visible()) {
				refresh();
			}
		} break;
		case NOTIFICATION_THEME_CHANGED: {
			mcp_copy_url->set_button_icon(get_editor_theme_icon(SNAME("ActionCopy")));
			mcp_copy_token->set_button_icon(get_editor_theme_icon(SNAME("ActionCopy")));
			mcp_copy_command->set_button_icon(get_editor_theme_icon(SNAME("ActionCopy")));
			mcp_open_config->set_button_icon(get_editor_theme_icon(SNAME("ExternalLink")));
			mcp_reload->set_button_icon(get_editor_theme_icon(SNAME("Reload")));
			for (int i = 0; i < provider_rows.size(); i++) {
				_update_key_status(i);
			}
		} break;
	}
}

AISettingsDialog::AISettingsDialog() {
	set_title(TTRC("AI Assistant Settings"));
	set_ok_button_text(TTRC("Close"));
	set_min_size(Size2(560, 520) * EDSCALE);

	ScrollContainer *scroll = memnew(ScrollContainer);
	scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	add_child(scroll);

	VBoxContainer *main_vb = memnew(VBoxContainer);
	main_vb->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	main_vb->add_theme_constant_override("separation", 6 * EDSCALE);
	scroll->add_child(main_vb);

	// Providers.
	main_vb->add_child(_make_header(TTR("Providers")));
	main_vb->add_child(_make_hint(TTR("API keys are stored in your user data folder, readable only by you, and never in the project or the editor settings. Environment variables take precedence over saved keys.")));
	providers_box = memnew(VBoxContainer);
	main_vb->add_child(providers_box);
	_build_provider_rows();

	main_vb->add_child(memnew(HSeparator));

	// MCP server.
	mcp_server_title = _make_header(TTR("MCP Server"));
	main_vb->add_child(mcp_server_title);
	main_vb->add_child(_make_hint(TTR("Lets external agents (Claude Code, Codex, Gemini CLI, Cursor...) use the editor's tools. It only listens on 127.0.0.1 and requires the token below.")));

	HBoxContainer *server_hb = memnew(HBoxContainer);
	main_vb->add_child(server_hb);
	mcp_enabled_check = memnew(CheckBox);
	mcp_enabled_check->set_text(TTRC("Enabled"));
	mcp_enabled_check->connect(SceneStringName(toggled), callable_mp(this, &AISettingsDialog::_mcp_enabled_toggled));
	server_hb->add_child(mcp_enabled_check);
	Control *spacer = memnew(Control);
	spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	server_hb->add_child(spacer);
	Label *port_label = memnew(Label);
	port_label->set_text(TTRC("Port"));
	server_hb->add_child(port_label);
	mcp_port_spin = memnew(SpinBox);
	mcp_port_spin->set_min(1024);
	mcp_port_spin->set_max(65535);
	mcp_port_spin->set_step(1);
	mcp_port_spin->set_value(AI_MCP_DEFAULT_PORT);
	mcp_port_spin->set_accessibility_name(TTRC("MCP server port"));
	mcp_port_spin->connect(SceneStringName(value_changed), callable_mp(this, &AISettingsDialog::_mcp_port_changed));
	server_hb->add_child(mcp_port_spin);

	mcp_info_box = memnew(VBoxContainer);
	main_vb->add_child(mcp_info_box);
	mcp_state_label = memnew(Label);
	mcp_info_box->add_child(mcp_state_label);

	GridContainer *info_grid = memnew(GridContainer);
	info_grid->set_columns(3);
	mcp_info_box->add_child(info_grid);

	struct InfoRow {
		const char *label;
		LineEdit **edit;
		Button **copy;
		int what;
	};
	const InfoRow info_rows[] = {
		{ TTRC("URL"), &mcp_url_edit, &mcp_copy_url, COPY_URL },
		{ TTRC("Token"), &mcp_token_edit, &mcp_copy_token, COPY_TOKEN },
		{ TTRC("Claude Code"), &mcp_command_edit, &mcp_copy_command, COPY_COMMAND },
	};
	for (const InfoRow &info_row : info_rows) {
		Label *l = memnew(Label);
		l->set_text(info_row.label);
		info_grid->add_child(l);
		LineEdit *edit = memnew(LineEdit);
		edit->set_editable(false);
		edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		edit->set_accessibility_name(info_row.label);
		info_grid->add_child(edit);
		*info_row.edit = edit;
		Button *copy = memnew(Button);
		copy->set_flat(true);
		copy->set_tooltip_text(TTRC("Copy to Clipboard"));
		copy->set_accessibility_name(TTRC("Copy to Clipboard"));
		copy->connect(SceneStringName(pressed), callable_mp(this, &AISettingsDialog::_copy_to_clipboard).bind(info_row.what));
		info_grid->add_child(copy);
		*info_row.copy = copy;
	}
	mcp_command_edit->set_tooltip_text(TTRC("Run this in a terminal to connect Claude Code to this editor. The copied command includes the token."));

	main_vb->add_child(memnew(HSeparator));

	// MCP client.
	mcp_client_title = _make_header(TTR("MCP Servers Used by the Assistant"));
	main_vb->add_child(mcp_client_title);
	main_vb->add_child(_make_hint(TTR("Tools of these servers are offered to the assistant. The file uses the common \"mcpServers\" format.")));
	HBoxContainer *config_hb = memnew(HBoxContainer);
	main_vb->add_child(config_hb);
	mcp_config_path_edit = memnew(LineEdit);
	mcp_config_path_edit->set_editable(false);
	mcp_config_path_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	mcp_config_path_edit->set_accessibility_name(TTRC("MCP servers file"));
	config_hb->add_child(mcp_config_path_edit);
	mcp_open_config = memnew(Button);
	mcp_open_config->set_text(TTRC("Open"));
	mcp_open_config->connect(SceneStringName(pressed), callable_mp(this, &AISettingsDialog::_open_mcp_config));
	config_hb->add_child(mcp_open_config);
	mcp_reload = memnew(Button);
	mcp_reload->set_text(TTRC("Reload"));
	mcp_reload->connect(SceneStringName(pressed), callable_mp(this, &AISettingsDialog::_reload_mcp_clients));
	config_hb->add_child(mcp_reload);
	mcp_status_box = memnew(VBoxContainer);
	main_vb->add_child(mcp_status_box);
}
