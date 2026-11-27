/**************************************************************************/
/*  ai_verify_runner.h                                                    */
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

#include "core/io/logger.h"
#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/os/mutex.h"
#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "servers/display/display_server_enums.h"

class FileAccess;
class SceneTree;

// Verification runner behind `--ai-verify <probe.gd>` (alias `--summer-verify`, for projects made with Summer Engine).
//
// It runs the project's main scene as a normal game, with a real renderer, in a window parked off-screen that never takes
// focus and never captures the mouse, with the Dummy audio driver and with user:// isolated in the output folder. The
// probe script is added as the node /root/SummerProbe before the main scene. Every engine error goes to
// <out>/errors.log; the probe writes <out>/results.json. The run ends by itself at most `max + 10` seconds after the first
// frame, and the runner writes a minimal results.json when the probe could not.
//
// main/main.cpp calls the hooks in this order: parse_cmdline_arg() for each argument, setup() once the project settings
// are loaded, override_window() before the display server is created, start() after the autoloads are added. shutdown()
// runs from the module's uninitialization.

struct AIVerifyOptions {
	String probe; // Probe script: absolute, relative to the working directory, or res://.
	String out_dir; // Where results.json, errors.log and frames go.
	String user_root; // Where user:// goes. Empty means <out_dir>/user.
	int max_seconds = 20;

	bool is_enabled() const { return !probe.is_empty(); }
};

// Logger that appends one line per error, warning, script or shader error to a file:
//   LEVEL|file:line|function|code|rationale
// LEVEL is Logger::error_type_string(). Safe to call from any thread; each line is flushed at once.
class AIVerifyErrorLogger : public Logger {
	Mutex mutex;
	Ref<FileAccess> file;

public:
	static String format_line(const char *p_function, const char *p_file, int p_line, const char *p_code, const char *p_rationale, ErrorType p_type);

	Error open(const String &p_path);
	void close();

	virtual void logv(const char *p_format, va_list p_list, bool p_err) override _PRINTF_FORMAT_ATTRIBUTE_2_0 {}
	virtual void log_error(const char *p_function, const char *p_file, int p_line, const char *p_code, const char *p_rationale, bool p_editor_notify = false, ErrorType p_type = ERR_ERROR, const Vector<Ref<ScriptBacktrace>> &p_script_backtraces = {}) override;
};

class AIVerifyRunner {
	static void _on_process_frame();
	static void _keep_window_parked();
	static void _backstop_thread(void *p_userdata);
	static void _write_fallback_results(bool p_engine_timeout);

public:
	static constexpr int CEILING_GRACE_SECONDS = 10; // Extra time after max_seconds before the engine ends the run.
	static constexpr int HARD_KILL_GRACE_SECONDS = 20; // Extra time after that before a stuck main thread is killed.
	static constexpr int BOOT_GRACE_SECONDS = 600; // Time allowed to load the main scene before the first frame.

	// Returns 0 when p_arg is not a verify flag, the number of arguments used (1, or 2 when the value is p_next) when it
	// is, or -1 when its value is missing or invalid (r_error says why). Accepts "--flag value" and "--flag=value".
	static int parse_cmdline_arg(const String &p_arg, const String *p_next, AIVerifyOptions &r_options, String &r_error);
	static bool is_cmdline_flag(const String &p_arg);

	// Hooks for main/main.cpp. They use the options parsed into the runner's own state.
	static int parse_cmdline_arg(const String &p_arg, const String *p_next);
	static bool is_enabled();
	static Error setup(bool p_is_tool);
	static void override_window(DisplayServerEnums::WindowMode &r_window_mode, uint32_t &r_window_flags, Vector2 &r_position);
	static void start(SceneTree *p_tree);
	static void shutdown();

	static const AIVerifyOptions &get_options();
	static Vector2i get_parked_window_position() { return Vector2i(-32000, -32000); }
	static String resolve_path(const String &p_path, const String &p_base_dir);
	static Array read_error_lines(const String &p_errors_log);
};
