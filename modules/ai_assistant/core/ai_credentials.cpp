/**************************************************************************/
/*  ai_credentials.cpp                                                    */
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

#include "ai_credentials.h"

#include "ai_settings.h"

#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"

// Keys are secrets: nothing in this file prints, logs or returns a key except get_api_key().
// Error messages never contain key material or the contents of the credentials file.

#define AI_CREDENTIALS_SECTION "api_keys"

static const BitField<FileAccess::UnixPermissionFlags> _owner_rw = FileAccess::UNIX_READ_OWNER | FileAccess::UNIX_WRITE_OWNER;

// Provider ids become ConfigFile keys: keep them to a safe character set.
static bool _is_valid_provider_id(const String &p_id) {
	if (p_id.is_empty() || p_id.length() > 64) {
		return false;
	}
	for (int i = 0; i < p_id.length(); i++) {
		const char32_t c = p_id[i];
		if (!(is_ascii_alphanumeric_char(c) || c == '_' || c == '-' || c == '.')) {
			return false;
		}
	}
	return true;
}

// Keys end up in HTTP headers: reject anything that could split a header or break the file.
static bool _is_valid_key(const String &p_key) {
	for (int i = 0; i < p_key.length(); i++) {
		const char32_t c = p_key[i];
		if (c < 0x20 || c == 0x7f) {
			return false;
		}
	}
	return true;
}

static void _restrict_permissions(const String &p_path) {
	if (!FileAccess::exists(p_path)) {
		return;
	}
	const BitField<FileAccess::UnixPermissionFlags> perms = FileAccess::get_unix_permissions(p_path);
	if ((int64_t(perms) & 0777) != int64_t(_owner_rw)) {
		FileAccess::set_unix_permissions(p_path, _owner_rw);
	}
}

static Ref<ConfigFile> _load_file() {
	const String path = AICredentials::get_credentials_path();
	if (!FileAccess::exists(path)) {
		return Ref<ConfigFile>();
	}
	_restrict_permissions(path); // Fix up files created by older builds or by hand.
	Ref<ConfigFile> cf;
	cf.instantiate();
	if (cf->load(path) != OK) {
		return Ref<ConfigFile>();
	}
	return cf;
}

static String _read_file_key(const String &p_provider_id) {
	if (!_is_valid_provider_id(p_provider_id)) {
		return String();
	}
	Ref<ConfigFile> cf = _load_file();
	if (cf.is_null()) {
		return String();
	}
	return cf->get_value(AI_CREDENTIALS_SECTION, p_provider_id, String());
}

// The environment variable that holds the key for this provider, if one is set. Empty otherwise.
static String _env_var_with_key(const String &p_provider_id) {
	const AIProviderPreset *preset = ai_find_provider_preset(p_provider_id);
	if (!preset || preset->env_var[0] == 0) {
		return String();
	}
	if (!OS::get_singleton()->get_environment(preset->env_var).is_empty()) {
		return preset->env_var;
	}
	if (p_provider_id == "gemini" && !OS::get_singleton()->get_environment("GOOGLE_API_KEY").is_empty()) {
		return "GOOGLE_API_KEY";
	}
	return String();
}

String AICredentials::get_credentials_path() {
	return ai_get_data_dir().path_join("credentials.cfg");
}

String AICredentials::get_api_key(const String &p_provider_id) {
	const String env_var = _env_var_with_key(p_provider_id);
	if (!env_var.is_empty()) {
		return OS::get_singleton()->get_environment(env_var).strip_edges();
	}
	return _read_file_key(p_provider_id);
}

bool AICredentials::has_api_key(const String &p_provider_id) {
	return !get_api_key(p_provider_id).is_empty();
}

String AICredentials::get_key_source(const String &p_provider_id) {
	const String env_var = _env_var_with_key(p_provider_id);
	if (!env_var.is_empty()) {
		return "env:" + env_var;
	}
	return _read_file_key(p_provider_id).is_empty() ? String() : String("file");
}

Error AICredentials::set_api_key(const String &p_provider_id, const String &p_key) {
	ERR_FAIL_COND_V_MSG(!_is_valid_provider_id(p_provider_id), ERR_INVALID_PARAMETER, "Invalid AI provider id.");
	const String key = p_key.strip_edges();
	ERR_FAIL_COND_V_MSG(!_is_valid_key(key), ERR_INVALID_PARAMETER, "The API key contains invalid characters.");

	const String path = get_credentials_path();
	Ref<ConfigFile> cf = _load_file();
	if (cf.is_null()) {
		cf.instantiate();
	}
	if (key.is_empty()) {
		if (!cf->has_section_key(AI_CREDENTIALS_SECTION, p_provider_id)) {
			return OK;
		}
		cf->erase_section_key(AI_CREDENTIALS_SECTION, p_provider_id);
	} else {
		cf->set_value(AI_CREDENTIALS_SECTION, p_provider_id, key);
	}

	// Only the owner may enter the folder or read the file. FileAccess writes to a temporary file and copies
	// the permissions of the existing file onto it before writing, so create the file with 0600 first: the
	// key is never on disk with wider permissions.
	FileAccess::set_unix_permissions(path.get_base_dir(), FileAccess::UNIX_READ_OWNER | FileAccess::UNIX_WRITE_OWNER | FileAccess::UNIX_EXECUTE_OWNER);
	if (!FileAccess::exists(path)) {
		Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
		ERR_FAIL_COND_V_MSG(f.is_null(), ERR_FILE_CANT_WRITE, "Could not create the AI credentials file.");
		f.unref();
	}
	_restrict_permissions(path);

	const Error err = cf->save(path);
	ERR_FAIL_COND_V_MSG(err != OK, err, "Could not save the AI credentials file.");
	_restrict_permissions(path);
	return OK;
}

String AICredentials::redact(const String &p_text) {
	if (p_text.is_empty()) {
		return p_text;
	}
	// Every key we know of: all preset environment variables (whatever provider is in use) and the file.
	Vector<String> keys;
	int count = 0;
	const AIProviderPreset *presets = ai_get_provider_presets(&count);
	for (int i = 0; i < count; i++) {
		if (presets[i].env_var[0] != 0) {
			keys.push_back(OS::get_singleton()->get_environment(presets[i].env_var).strip_edges());
		}
	}
	keys.push_back(OS::get_singleton()->get_environment("GOOGLE_API_KEY").strip_edges());
	Ref<ConfigFile> cf = _load_file();
	if (cf.is_valid() && cf->has_section(AI_CREDENTIALS_SECTION)) {
		for (const String &provider : cf->get_section_keys(AI_CREDENTIALS_SECTION)) {
			keys.push_back(String(cf->get_value(AI_CREDENTIALS_SECTION, provider, String())));
		}
	}

	String out = p_text;
	for (const String &key : keys) {
		// Short values (placeholders like "none", or empty) are not secrets and would mangle the text.
		if (key.length() >= 8) {
			out = out.replace(key, "***");
		}
	}
	return out;
}
