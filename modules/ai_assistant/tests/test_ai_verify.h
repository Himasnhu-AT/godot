/**************************************************************************/
/*  test_ai_verify.h                                                      */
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

#include "../runtime/ai_verify_runner.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

namespace TestAIVerify {

TEST_CASE("[AI][Verify] Error line has the shape LEVEL|file:line|function|code|rationale") {
	// Arrange
	const char *function = "_ready";
	const char *file = "res://player.gd";

	// Act
	const String script_error = AIVerifyErrorLogger::format_line(function, file, 12, "Invalid call.", "", Logger::ERR_SCRIPT);
	const String engine_error = AIVerifyErrorLogger::format_line("get_node", "scene/main/node.cpp", 1760, "Node not found: \"Hud\".", "Check the path.", Logger::ERR_ERROR);
	const String warning = AIVerifyErrorLogger::format_line("load", "core/io/resource_loader.cpp", 7, "Invalid UID", nullptr, Logger::ERR_WARNING);
	const String shader = AIVerifyErrorLogger::format_line(nullptr, nullptr, 0, "Bad", "Two\nlines\r\nhere", Logger::ERR_SHADER);

	// Assert
	CHECK(script_error == "SCRIPT ERROR|res://player.gd:12|_ready|Invalid call.|");
	CHECK(engine_error == "ERROR|scene/main/node.cpp:1760|get_node|Node not found: \"Hud\".|Check the path.");
	CHECK(warning == "WARNING|core/io/resource_loader.cpp:7|load|Invalid UID|");
	CHECK(shader == "SHADER ERROR|:0||Bad|Two lines here");
	CHECK(shader.find_char('\n') == -1);
}

TEST_CASE("[AI][Verify] Error logger writes one flushed line per error") {
	// Arrange
	const String dir = TestUtils::get_temp_path("ai_verify_logger");
	DirAccess::make_dir_recursive_absolute(dir);
	const String path = dir.path_join("errors.log");
	AIVerifyErrorLogger logger;
	const Error open_err = logger.open(path);

	// Act
	logger.log_error("f", "a.cpp", 1, "first", "", false, Logger::ERR_ERROR);
	logger.log_error("g", "res://b.gd", 2, "second", "why", false, Logger::ERR_WARNING);
	const Array before_close = AIVerifyRunner::read_error_lines(path); // Readable while the logger is still open.
	logger.close();
	logger.log_error("h", "c.cpp", 3, "after close", "", false, Logger::ERR_ERROR);
	const Array after_close = AIVerifyRunner::read_error_lines(path);

	// Assert
	CHECK(open_err == OK);
	REQUIRE(before_close.size() == 2);
	CHECK(String(before_close[0]) == "ERROR|a.cpp:1|f|first|");
	CHECK(String(before_close[1]) == "WARNING|res://b.gd:2|g|second|why");
	CHECK(after_close.size() == 2);
	DirAccess::remove_absolute(path);
	DirAccess::remove_absolute(dir);
}

TEST_CASE("[AI][Verify] Verify flags parse in both spellings and both value forms") {
	// Arrange
	AIVerifyOptions options;
	String error;
	const String probe = "/tmp/probe.gd";
	const String out = "/tmp/out";
	const String max = "45";

	// Act
	const int probe_used = AIVerifyRunner::parse_cmdline_arg("--summer-verify", &probe, options, error);
	const int out_used = AIVerifyRunner::parse_cmdline_arg("--ai-verify-out", &out, options, error);
	const int max_used = AIVerifyRunner::parse_cmdline_arg("--summer-verify-max", &max, options, error);
	const int root_used = AIVerifyRunner::parse_cmdline_arg("--ai-verify-user-root=/tmp/user", nullptr, options, error);
	AIVerifyOptions inline_options;
	const int inline_used = AIVerifyRunner::parse_cmdline_arg("--ai-verify=res://tests/probe.gd", &max, inline_options, error);

	// Assert
	CHECK(probe_used == 2);
	CHECK(out_used == 2);
	CHECK(max_used == 2);
	CHECK(root_used == 1);
	CHECK(inline_used == 1);
	CHECK(options.probe == probe);
	CHECK(options.out_dir == out);
	CHECK(options.max_seconds == 45);
	CHECK(options.user_root == "/tmp/user");
	CHECK(options.is_enabled());
	CHECK(inline_options.probe == "res://tests/probe.gd");
	CHECK(inline_options.max_seconds == 20); // The default.
	CHECK(error.is_empty());
}

TEST_CASE("[AI][Verify] Missing or invalid verify flag values are rejected") {
	// Arrange
	AIVerifyOptions options;
	const String next_flag = "--path";
	const String zero = "0";
	const String words = "soon";
	String missing_error;
	String flag_error;
	String zero_error;
	String words_error;
	String empty_error;

	// Act
	const int missing = AIVerifyRunner::parse_cmdline_arg("--ai-verify", nullptr, options, missing_error);
	const int followed_by_flag = AIVerifyRunner::parse_cmdline_arg("--ai-verify-out", &next_flag, options, flag_error);
	const int zero_max = AIVerifyRunner::parse_cmdline_arg("--ai-verify-max", &zero, options, zero_error);
	const int words_max = AIVerifyRunner::parse_cmdline_arg("--summer-verify-max", &words, options, words_error);
	const int empty_inline = AIVerifyRunner::parse_cmdline_arg("--ai-verify=", nullptr, options, empty_error);

	// Assert
	CHECK(missing == -1);
	CHECK(followed_by_flag == -1);
	CHECK(zero_max == -1);
	CHECK(words_max == -1);
	CHECK(empty_inline == -1);
	CHECK(missing_error.contains("--ai-verify"));
	CHECK(words_error.contains("soon"));
	CHECK_FALSE(options.is_enabled());
	CHECK(options.max_seconds == 20);
}

TEST_CASE("[AI][Verify] Arguments that only look like verify flags are left alone") {
	// Arrange
	AIVerifyOptions options;
	String error;
	const String value = "x";

	// Act
	const int other = AIVerifyRunner::parse_cmdline_arg("--verbose", &value, options, error);
	const int longer = AIVerifyRunner::parse_cmdline_arg("--ai-verifyx", &value, options, error);
	const int unknown_suffix = AIVerifyRunner::parse_cmdline_arg("--summer-verify-output", &value, options, error);

	// Assert
	CHECK(other == 0);
	CHECK(longer == 0);
	CHECK(unknown_suffix == 0);
	CHECK_FALSE(AIVerifyRunner::is_cmdline_flag("--ai-verifyx"));
	CHECK(AIVerifyRunner::is_cmdline_flag("--summer-verify-user-root=/tmp"));
	CHECK_FALSE(options.is_enabled());
	CHECK(error.is_empty());
}

TEST_CASE("[AI][Verify] Probe and output paths resolve against the start folder") {
	// Arrange
	const String base = "/home/me/game";

	// Act
	const String relative = AIVerifyRunner::resolve_path("tests/probe.gd", base);
	const String dotted = AIVerifyRunner::resolve_path("../out/./run", base);
	const String absolute = AIVerifyRunner::resolve_path("/tmp/probe.gd", base);
	const String res = AIVerifyRunner::resolve_path("res://tests/probe.gd", base);

	// Assert
	CHECK(relative == "/home/me/game/tests/probe.gd");
	CHECK(dotted == "/home/me/out/run");
	CHECK(absolute == "/tmp/probe.gd");
	CHECK(res == "res://tests/probe.gd");
}

} // namespace TestAIVerify
