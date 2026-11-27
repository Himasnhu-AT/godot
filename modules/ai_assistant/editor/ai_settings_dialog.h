/**************************************************************************/
/*  ai_settings_dialog.h                                                  */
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

// Owned by W5. API keys, provider endpoints and the MCP server/client settings in one dialog.
// Stored keys are never shown: the dialog only says where a key comes from.

#include "scene/gui/dialogs.h"

class Button;
class CheckBox;
class GridContainer;
class Label;
class LineEdit;
class SpinBox;
class VBoxContainer;

class AISettingsDialog : public AcceptDialog {
	GDCLASS(AISettingsDialog, AcceptDialog);

	struct ProviderRow {
		String id;
		Label *title = nullptr;
		Label *key_status = nullptr;
		LineEdit *key_edit = nullptr;
		Button *save_button = nullptr;
		Button *clear_button = nullptr;
		LineEdit *model_edit = nullptr;
		LineEdit *base_url_edit = nullptr;
	};

	Vector<ProviderRow> provider_rows;
	VBoxContainer *providers_box = nullptr;

	Label *mcp_server_title = nullptr;
	CheckBox *mcp_enabled_check = nullptr;
	SpinBox *mcp_port_spin = nullptr;
	VBoxContainer *mcp_info_box = nullptr;
	Label *mcp_state_label = nullptr;
	LineEdit *mcp_url_edit = nullptr;
	LineEdit *mcp_token_edit = nullptr;
	LineEdit *mcp_command_edit = nullptr;
	Button *mcp_copy_url = nullptr;
	Button *mcp_copy_token = nullptr;
	Button *mcp_copy_command = nullptr;
	String mcp_url;
	String mcp_token;
	String mcp_command;

	Label *mcp_client_title = nullptr;
	LineEdit *mcp_config_path_edit = nullptr;
	Button *mcp_open_config = nullptr;
	Button *mcp_reload = nullptr;
	VBoxContainer *mcp_status_box = nullptr;

	bool updating = false;

	void _build_provider_rows();
	void _update_key_status(int p_row);
	void _update_mcp_server_info();
	void _update_mcp_client_status();
	void _set_editor_setting(const String &p_name, const Variant &p_value);

	void _save_key(int p_row);
	void _clear_key(int p_row);
	void _key_text_changed(const String &p_text, int p_row);
	void _key_submitted(const String &p_text, int p_row);
	void _provider_field_changed(int p_row);
	void _provider_field_submitted(const String &p_text, int p_row);
	void _mcp_enabled_toggled(bool p_enabled);
	void _mcp_port_changed(double p_value);
	void _copy_to_clipboard(int p_what);
	void _open_mcp_config();
	void _reload_mcp_clients();

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	// Refreshes every field from the settings, the credentials file and the MCP singletons.
	void refresh();

	AISettingsDialog();
};
