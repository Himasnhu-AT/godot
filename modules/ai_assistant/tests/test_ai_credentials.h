/**************************************************************************/
/*  test_ai_credentials.h                                                 */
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

#include "../core/ai_credentials.h"
#include "support/temp_data_dir.h"

#include "core/io/file_access.h"
#include "core/os/os.h"
#include "tests/test_macros.h"

namespace TestAICredentials {

// Sets an environment variable for the lifetime of the object and restores the previous value.
class ScopedEnv {
	String name;
	String previous;
	bool had_previous = false;

public:
	ScopedEnv(const String &p_name, const String &p_value) :
			name(p_name) {
		had_previous = OS::get_singleton()->has_environment(p_name);
		previous = OS::get_singleton()->get_environment(p_name);
		if (p_value.is_empty()) {
			OS::get_singleton()->unset_environment(p_name);
		} else {
			OS::get_singleton()->set_environment(p_name, p_value);
		}
	}

	~ScopedEnv() {
		if (had_previous) {
			OS::get_singleton()->set_environment(name, previous);
		} else {
			OS::get_singleton()->unset_environment(name);
		}
	}
};

// A provider id that is not a preset: it has no environment variable, so only the file is used.
static const char *TEST_PROVIDER = "w5_test_provider";

TEST_CASE("[AI][Credentials] Saved key is returned, reported as from the file and cleared") {
	// Arrange
	AITempDataDir data_dir("credentials_set_get");

	// Act
	const Error set_err = AICredentials::set_api_key(TEST_PROVIDER, "  sk-test-0123456789  ");
	const String key = AICredentials::get_api_key(TEST_PROVIDER);
	const String source = AICredentials::get_key_source(TEST_PROVIDER);
	const Error clear_err = AICredentials::set_api_key(TEST_PROVIDER, "");

	// Assert
	CHECK(set_err == OK);
	CHECK(key == "sk-test-0123456789");
	CHECK(source == "file");
	CHECK(clear_err == OK);
	CHECK_FALSE(AICredentials::has_api_key(TEST_PROVIDER));
	CHECK(AICredentials::get_key_source(TEST_PROVIDER).is_empty());
	CHECK(AICredentials::get_credentials_path().begins_with(data_dir.get_path()));
}

TEST_CASE("[AI][Credentials] Credentials file is readable by its owner only") {
	// Arrange
	AITempDataDir data_dir("credentials_permissions");

	// Act
	AICredentials::set_api_key(TEST_PROVIDER, "sk-test-permissions");
	const int64_t perms = int64_t(FileAccess::get_unix_permissions(AICredentials::get_credentials_path()));

	// Assert
	CHECK((perms & 0777) == (FileAccess::UNIX_READ_OWNER | FileAccess::UNIX_WRITE_OWNER));
}

TEST_CASE("[AI][Credentials] Environment variable takes precedence over the saved key") {
	// Arrange: "custom" reads AI_CUSTOM_API_KEY.
	AITempDataDir data_dir("credentials_env");
	AICredentials::set_api_key("custom", "sk-saved-key-000000");
	ScopedEnv env("AI_CUSTOM_API_KEY", "sk-env-key-11111111");

	// Act
	const String key = AICredentials::get_api_key("custom");
	const String source = AICredentials::get_key_source("custom");

	// Assert
	CHECK(key == "sk-env-key-11111111");
	CHECK(source == "env:AI_CUSTOM_API_KEY");
}

TEST_CASE("[AI][Credentials] Saved key is used when the environment variable is empty") {
	// Arrange
	AITempDataDir data_dir("credentials_env_empty");
	ScopedEnv env("AI_CUSTOM_API_KEY", "");
	AICredentials::set_api_key("custom", "sk-saved-key-222222");

	// Act
	const String key = AICredentials::get_api_key("custom");

	// Assert
	CHECK(key == "sk-saved-key-222222");
	CHECK(AICredentials::get_key_source("custom") == "file");
}

TEST_CASE("[AI][Credentials] redact() hides saved and environment keys") {
	// Arrange
	AITempDataDir data_dir("credentials_redact");
	AICredentials::set_api_key(TEST_PROVIDER, "sk-file-secret-333");
	ScopedEnv env("AI_CUSTOM_API_KEY", "sk-env-secret-4444");
	const String text = "headers: x-api-key: sk-file-secret-333, Authorization: Bearer sk-env-secret-4444; short";

	// Act
	const String redacted = AICredentials::redact(text);

	// Assert
	CHECK_FALSE(redacted.contains("sk-file-secret-333"));
	CHECK_FALSE(redacted.contains("sk-env-secret-4444"));
	CHECK(redacted.contains("***"));
	CHECK(redacted.contains("short"));
}

TEST_CASE("[AI][Credentials] Keys with line breaks and invalid provider ids are rejected") {
	// Arrange
	AITempDataDir data_dir("credentials_invalid");

	// Act
	ERR_PRINT_OFF;
	const Error newline_err = AICredentials::set_api_key(TEST_PROVIDER, "sk-abc\r\nX-Evil: 1");
	const Error id_err = AICredentials::set_api_key("bad id]", "sk-valid-key-555");
	ERR_PRINT_ON;

	// Assert
	CHECK(newline_err == ERR_INVALID_PARAMETER);
	CHECK(id_err == ERR_INVALID_PARAMETER);
	CHECK_FALSE(AICredentials::has_api_key(TEST_PROVIDER));
}

} // namespace TestAICredentials
