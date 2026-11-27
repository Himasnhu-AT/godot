/**************************************************************************/
/*  ai_credentials.h                                                      */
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

// FROZEN CONTRACT (milestone 1). Implementation owned by W5.
//
// API keys are never stored in the project or in editor_settings-*.tres, and never logged.
// Lookup order: the provider's environment variable, then <ai_get_data_dir()>/credentials.cfg (mode 0600).

#include "core/string/ustring.h"

class AICredentials {
public:
	static String get_credentials_path();
	static String get_api_key(const String &p_provider_id);
	static bool has_api_key(const String &p_provider_id);
	// "env:<NAME>", "file" or "" (none).
	static String get_key_source(const String &p_provider_id);
	// Stores the key in the credentials file. An empty key removes it.
	static Error set_api_key(const String &p_provider_id, const String &p_key);
	// Replaces every known key that appears in p_text with "***". Use before logging anything that
	// may contain request data.
	static String redact(const String &p_text);
};
