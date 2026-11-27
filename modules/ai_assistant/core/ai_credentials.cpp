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
#include "core/io/file_access.h"
#include "core/os/os.h"

String AICredentials::get_credentials_path() {
	return ai_get_data_dir().path_join("credentials.cfg");
}

static String _read_file_key(const String &p_provider_id) {
	const String path = AICredentials::get_credentials_path();
	if (!FileAccess::exists(path)) {
		return String();
	}
	Ref<ConfigFile> cf;
	cf.instantiate();
	if (cf->load(path) != OK) {
		return String();
	}
	return cf->get_value("api_keys", p_provider_id, String());
}

String AICredentials::get_api_key(const String &p_provider_id) {
	const AIProviderPreset *preset = ai_find_provider_preset(p_provider_id);
	if (preset && preset->env_var[0] != 0) {
		const String env = OS::get_singleton()->get_environment(preset->env_var);
		if (!env.is_empty()) {
			return env;
		}
		if (p_provider_id == "gemini") {
			const String google = OS::get_singleton()->get_environment("GOOGLE_API_KEY");
			if (!google.is_empty()) {
				return google;
			}
		}
	}
	return _read_file_key(p_provider_id);
}

bool AICredentials::has_api_key(const String &p_provider_id) {
	return !get_api_key(p_provider_id).is_empty();
}

String AICredentials::get_key_source(const String &p_provider_id) {
	const AIProviderPreset *preset = ai_find_provider_preset(p_provider_id);
	if (preset && preset->env_var[0] != 0 && !OS::get_singleton()->get_environment(preset->env_var).is_empty()) {
		return String("env:") + preset->env_var;
	}
	if (p_provider_id == "gemini" && !OS::get_singleton()->get_environment("GOOGLE_API_KEY").is_empty()) {
		return "env:GOOGLE_API_KEY";
	}
	return _read_file_key(p_provider_id).is_empty() ? String() : String("file");
}

Error AICredentials::set_api_key(const String &p_provider_id, const String &p_key) {
	const String path = get_credentials_path();
	Ref<ConfigFile> cf;
	cf.instantiate();
	if (FileAccess::exists(path)) {
		cf->load(path);
	}
	if (p_key.is_empty()) {
		if (cf->has_section_key("api_keys", p_provider_id)) {
			cf->erase_section_key("api_keys", p_provider_id);
		}
	} else {
		cf->set_value("api_keys", p_provider_id, p_key.strip_edges());
	}
	const Error err = cf->save(path);
	ERR_FAIL_COND_V_MSG(err != OK, err, "Could not save AI credentials file.");
	FileAccess::set_unix_permissions(path, FileAccess::UNIX_READ_OWNER | FileAccess::UNIX_WRITE_OWNER);
	return OK;
}

String AICredentials::redact(const String &p_text) {
	String out = p_text;
	int count = 0;
	const AIProviderPreset *presets = ai_get_provider_presets(&count);
	for (int i = 0; i < count; i++) {
		const String key = get_api_key(presets[i].id);
		if (key.length() >= 8) {
			out = out.replace(key, "***");
		}
	}
	return out;
}
