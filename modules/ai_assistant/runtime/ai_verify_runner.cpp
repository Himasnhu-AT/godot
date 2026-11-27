/**************************************************************************/
/*  ai_verify_runner.cpp                                                  */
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

#include "ai_verify_runner.h"

#include "core/config/project_settings.h"
#include "core/input/input.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/templates/safe_refcount.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "servers/display/display_server.h"

namespace {

// Name of the probe node, so it is /root/SummerProbe as in Summer Engine's verify runs.
const char *const PROBE_NODE_NAME = "SummerProbe";
const char *const FLAG_PREFIXES[] = { "--ai-verify", "--summer-verify" };
const char *const FLAG_SUFFIXES[] = { "", "-out", "-max", "-user-root" };

struct AIVerifyState {
	AIVerifyOptions options;
	bool active = false; // setup() succeeded, so this process is a verify run.
	AIVerifyErrorLogger *logger = nullptr; // Owned by the OS's logger once added.
	String results_path;
	String errors_log_path;
	uint64_t start_usec = 0;
	SafeNumeric<uint64_t> first_frame_usec;
	uint64_t frame_count = 0;
	bool probe_failed = false;
	bool quit_requested = false;
	bool engine_timeout = false;
	Object *output_keeper = nullptr;
	Thread backstop;
	SafeFlag stop_backstop;
	Mutex results_mutex;
};

AIVerifyState *state = nullptr;

AIVerifyState *get_state() {
	if (!state) {
		state = memnew(AIVerifyState);
	}
	return state;
}

uint64_t seconds_to_usec(int64_t p_seconds) {
	return uint64_t(MAX(p_seconds, 0)) * 1000000;
}

void set_if_present(Object *p_object, const StringName &p_property, const Variant &p_value) {
	bool valid = false;
	p_object->set(p_property, p_value, &valid);
}

} // namespace

// AIVerifyErrorLogger

String AIVerifyErrorLogger::format_line(const char *p_function, const char *p_file, int p_line, const char *p_code, const char *p_rationale, ErrorType p_type) {
	const String level = String(error_type_string(p_type));
	const String file_name = p_file ? String::utf8(p_file) : String();
	const String function = p_function ? String::utf8(p_function) : String();
	const String code = p_code ? String::utf8(p_code) : String();
	const String rationale = p_rationale ? String::utf8(p_rationale) : String();
	const String line = level + "|" + file_name + ":" + itos(p_line) + "|" + function + "|" + code + "|" + rationale;
	// One error per line, whatever the message contains.
	return line.replace("\r\n", " ").replace_char('\n', ' ').replace_char('\r', ' ');
}

Error AIVerifyErrorLogger::open(const String &p_path) {
	Error err = OK;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::WRITE, &err);
	if (f.is_null()) {
		return err == OK ? ERR_CANT_OPEN : err;
	}
	MutexLock lock(mutex);
	file = f;
	return OK;
}

void AIVerifyErrorLogger::close() {
	MutexLock lock(mutex);
	file.unref();
}

void AIVerifyErrorLogger::log_error(const char *p_function, const char *p_file, int p_line, const char *p_code, const char *p_rationale, bool p_editor_notify, ErrorType p_type, const Vector<Ref<ScriptBacktrace>> &p_script_backtraces) {
	// Writing the file can itself report an error on this thread; drop that one instead of recursing.
	static thread_local bool writing = false;
	if (writing || !should_log(true)) {
		return;
	}
	writing = true;
	const String line = format_line(p_function, p_file, p_line, p_code, p_rationale, p_type);
	{
		MutexLock lock(mutex);
		if (file.is_valid()) {
			file->store_line(line);
			file->flush();
		}
	}
	writing = false;
}

// AIVerifyRunner: argument parsing

bool AIVerifyRunner::is_cmdline_flag(const String &p_arg) {
	const int equals = p_arg.find_char('=');
	const String name = equals >= 0 ? p_arg.substr(0, equals) : p_arg;
	for (const char *prefix : FLAG_PREFIXES) {
		for (const char *suffix : FLAG_SUFFIXES) {
			if (name == String(prefix) + suffix) {
				return true;
			}
		}
	}
	return false;
}

int AIVerifyRunner::parse_cmdline_arg(const String &p_arg, const String *p_next, AIVerifyOptions &r_options, String &r_error) {
	if (!is_cmdline_flag(p_arg)) {
		return 0;
	}
	const int equals = p_arg.find_char('=');
	const String name = equals >= 0 ? p_arg.substr(0, equals) : p_arg;
	String value;
	int used = 1;
	if (equals >= 0) {
		value = p_arg.substr(equals + 1).strip_edges();
	} else if (p_next && !p_next->begins_with("--")) {
		value = p_next->strip_edges();
		used = 2;
	}
	if (value.is_empty()) {
		r_error = vformat("Missing value for %s.", name);
		return -1;
	}

	if (name.ends_with("-out")) {
		r_options.out_dir = value;
	} else if (name.ends_with("-max")) {
		if (!value.is_valid_int() || value.to_int() <= 0) {
			r_error = vformat("Invalid value for %s: \"%s\" (expected a whole number of seconds, 1 or more).", name, value);
			return -1;
		}
		r_options.max_seconds = (int)MIN(value.to_int(), (int64_t)86400);
	} else if (name.ends_with("-user-root")) {
		r_options.user_root = value;
	} else {
		r_options.probe = value;
	}
	return used;
}

int AIVerifyRunner::parse_cmdline_arg(const String &p_arg, const String *p_next) {
	String error;
	const int used = parse_cmdline_arg(p_arg, p_next, get_state()->options, error);
	if (used < 0) {
		OS::get_singleton()->print("%s\n", error.utf8().get_data());
	}
	return used;
}

bool AIVerifyRunner::is_enabled() {
	return state && state->options.is_enabled();
}

const AIVerifyOptions &AIVerifyRunner::get_options() {
	return get_state()->options;
}

String AIVerifyRunner::resolve_path(const String &p_path, const String &p_base_dir) {
	if (p_path.is_empty() || p_path.begins_with("res://") || p_path.begins_with("user://")) {
		return p_path;
	}
	const String path = p_path.replace_char('\\', '/');
	if (path.is_absolute_path()) {
		return path.simplify_path();
	}
	return p_base_dir.path_join(path).simplify_path();
}

Array AIVerifyRunner::read_error_lines(const String &p_errors_log) {
	Array lines;
	if (!FileAccess::exists(p_errors_log)) {
		return lines;
	}
	const Vector<String> raw = FileAccess::get_file_as_string(p_errors_log).split("\n", false);
	for (const String &line : raw) {
		if (!line.strip_edges().is_empty()) {
			lines.push_back(line.strip_edges());
		}
	}
	return lines;
}

// AIVerifyRunner: hooks

Error AIVerifyRunner::setup(bool p_is_tool) {
	if (!is_enabled()) {
		return OK;
	}
	ERR_FAIL_COND_V_MSG(p_is_tool, ERR_INVALID_PARAMETER, "--ai-verify runs a project as a game. It needs a project (--path) and can't be combined with the editor, the project manager or a command-line tool.");

	AIVerifyOptions &options = state->options;
	ProjectSettings *ps = ProjectSettings::get_singleton();
	// Relative paths are relative to the directory the command was started from, not to --path.
	String base_dir = OS::get_singleton()->get_environment("PWD");
	if (!base_dir.is_absolute_path()) {
		Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
		base_dir = da->get_current_dir();
	}

	options.probe = resolve_path(options.probe, base_dir);
	if (!options.probe.begins_with("res://")) {
		options.probe = ps->localize_path(options.probe); // A probe inside the project loads as res://, like its base class.
	}
	ERR_FAIL_COND_V_MSG(!FileAccess::exists(options.probe), ERR_FILE_NOT_FOUND, vformat("--ai-verify: probe script not found: %s", options.probe));

	if (options.out_dir.is_empty()) {
		options.out_dir = OS::get_singleton()->get_temp_path().path_join("godot_ai_verify").path_join(itos(OS::get_singleton()->get_process_id()));
	}
	options.out_dir = resolve_path(options.out_dir, base_dir);
	if (options.out_dir.begins_with("res://")) {
		options.out_dir = ps->globalize_path(options.out_dir);
	}
	ERR_FAIL_COND_V_MSG(!options.out_dir.is_absolute_path(), ERR_INVALID_PARAMETER, "--ai-verify-out must be a folder on disk.");
	Error err = DirAccess::make_dir_recursive_absolute(options.out_dir);
	ERR_FAIL_COND_V_MSG(err != OK && err != ERR_ALREADY_EXISTS, err, vformat("--ai-verify: can't create the output folder %s.", options.out_dir));

	state->results_path = options.out_dir.path_join("results.json");
	state->errors_log_path = options.out_dir.path_join("errors.log");
	// Stale results from an earlier run would read as this run's.
	for (const String &stale : { state->results_path, state->errors_log_path }) {
		if (FileAccess::exists(stale)) {
			DirAccess::remove_absolute(stale);
		}
	}
	// Keep the import pass away from saved frames when the output folder is inside the project.
	const String res_dir = ps->get_resource_path();
	if (!res_dir.is_empty() && options.out_dir.begins_with(res_dir + "/")) {
		const String gdignore = options.out_dir.path_join(".gdignore");
		if (!FileAccess::exists(gdignore)) {
			Ref<FileAccess> f = FileAccess::open(gdignore, FileAccess::WRITE);
		}
	}

	// Isolate user:// (saves, settings, logs) so runs are repeatable and never touch real saves. The OS user data folder
	// is derived from these variables; moving it needs no engine change.
	options.user_root = resolve_path(options.user_root.is_empty() ? options.out_dir.path_join("user") : options.user_root, base_dir);
	err = DirAccess::make_dir_recursive_absolute(options.user_root);
	ERR_FAIL_COND_V_MSG(err != OK && err != ERR_ALREADY_EXISTS, err, vformat("--ai-verify: can't create the user data folder %s.", options.user_root));
#if defined(MACOS_ENABLED)
	OS::get_singleton()->set_environment("HOME", options.user_root);
#elif defined(WINDOWS_ENABLED)
	OS::get_singleton()->set_environment("APPDATA", options.user_root);
#else
	OS::get_singleton()->set_environment("XDG_DATA_HOME", options.user_root);
#endif
	const String user_dir = OS::get_singleton()->get_user_data_dir();
	if (!user_dir.begins_with(options.user_root)) {
		WARN_PRINT(vformat("--ai-verify: user:// is %s, outside the isolated folder %s.", user_dir, options.user_root));
	}

	state->logger = memnew(AIVerifyErrorLogger);
	err = state->logger->open(state->errors_log_path);
	if (err != OK) {
		memdelete(state->logger);
		state->logger = nullptr;
		ERR_FAIL_V_MSG(err, vformat("--ai-verify: can't write %s.", state->errors_log_path));
	}
	OS::get_singleton()->add_logger(state->logger);

	state->active = true;
	print_line(vformat("AI verify: probe %s, output %s, user:// %s, max %d s.", options.probe, options.out_dir, user_dir, options.max_seconds));
	return OK;
}

void AIVerifyRunner::override_window(DisplayServerEnums::WindowMode &r_window_mode, uint32_t &r_window_flags, Vector2 &r_position) {
	if (!state || !state->active) {
		return;
	}
	// Windowed, off-screen, never focused and never on top: the game renders real frames without being seen or
	// taking the keyboard.
	r_window_mode = DisplayServerEnums::WINDOW_MODE_WINDOWED;
	r_window_flags &= ~uint32_t(DisplayServerEnums::WINDOW_FLAG_ALWAYS_ON_TOP_BIT);
	// Borderless too: some window managers (macOS) pull a titled window back on screen, but leave a borderless one.
	r_window_flags |= DisplayServerEnums::WINDOW_FLAG_NO_FOCUS_BIT | DisplayServerEnums::WINDOW_FLAG_BORDERLESS_BIT;
	r_position = Vector2(get_parked_window_position());
}

void AIVerifyRunner::start(SceneTree *p_tree) {
	if (!state || !state->active) {
		return;
	}
	ERR_FAIL_NULL(p_tree);
	state->start_usec = OS::get_singleton()->get_ticks_usec();

	// The game may ask for a captured mouse; the effective mode stays visible, so the real cursor is never grabbed.
	Input *input = Input::get_singleton();
	if (input) {
		input->set_mouse_mode_override(Input::MouseMode::MOUSE_MODE_VISIBLE);
		input->set_mouse_mode_override_enabled(true);
	}
	// An off-screen window counts as occluded on some platforms, which would stop drawing; keep presenting frames.
	DisplayServer *ds = DisplayServer::get_singleton();
	if (ds) {
		state->output_keeper = memnew(Object);
		ds->register_additional_output(state->output_keeper);
	}
	_keep_window_parked();

	p_tree->connect(SNAME("process_frame"), callable_mp_static(&AIVerifyRunner::_on_process_frame));
	state->stop_backstop.clear();
	state->backstop.start(&AIVerifyRunner::_backstop_thread, nullptr);

	const String &probe_path = state->options.probe;
	Ref<Script> script = ResourceLoader::load(probe_path, "Script");
	if (script.is_null() || !script->can_instantiate()) {
		ERR_PRINT(vformat("AI verify: can't load the probe script %s (see the errors before this one).", probe_path));
		state->probe_failed = true;
		return;
	}
	const StringName base_type = script->get_instance_base_type();
	if (!ClassDB::is_parent_class(base_type, SNAME("Node"))) {
		ERR_PRINT(vformat("AI verify: the probe script %s must extend Node (it extends %s).", probe_path, base_type));
		state->probe_failed = true;
		return;
	}
	Node *probe = Object::cast_to<Node>(ClassDB::instantiate(base_type));
	if (!probe) {
		ERR_PRINT(vformat("AI verify: can't instantiate the probe script %s.", probe_path));
		state->probe_failed = true;
		return;
	}
	probe->set_script(script);
	probe->set_name(PROBE_NODE_NAME);
	// Set before the probe enters the tree, so _enter_tree() and _ready() see them.
	set_if_present(probe, SNAME("summer_out_dir"), state->options.out_dir);
	set_if_present(probe, SNAME("summer_max_seconds"), state->options.max_seconds);
	set_if_present(probe, SNAME("ai_out_dir"), state->options.out_dir);
	set_if_present(probe, SNAME("ai_max_seconds"), state->options.max_seconds);
	for (int i = 0; i < ScriptServer::get_language_count(); i++) {
		ScriptServer::get_language(i)->add_global_constant(PROBE_NODE_NAME, probe);
	}
	p_tree->get_root()->add_child(probe);
}

void AIVerifyRunner::_on_process_frame() {
	if (!state || !state->active) {
		return;
	}
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	if (state->first_frame_usec.get() == 0) {
		state->first_frame_usec.set(now);
	}
	if (state->frame_count++ % 10 == 0) {
		_keep_window_parked();
	}
	if (state->quit_requested) {
		return;
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (state->probe_failed) {
		print_line("AI verify: the probe did not start; ending the run.");
	} else if (now - state->first_frame_usec.get() >= seconds_to_usec(state->options.max_seconds + CEILING_GRACE_SECONDS)) {
		state->engine_timeout = true;
		print_line(vformat("AI verify: the probe did not finish within %d s; ending the run.", state->options.max_seconds + CEILING_GRACE_SECONDS));
	} else {
		return;
	}
	state->quit_requested = true;
	if (tree) {
		tree->quit(0);
	}
}

void AIVerifyRunner::_keep_window_parked() {
	DisplayServer *ds = DisplayServer::get_singleton();
	if (ds && ds->get_name() != "headless") {
		const DisplayServerEnums::WindowID window = DisplayServerEnums::MAIN_WINDOW_ID;
		if (ds->window_get_mode(window) != DisplayServerEnums::WINDOW_MODE_WINDOWED) {
			ds->window_set_mode(DisplayServerEnums::WINDOW_MODE_WINDOWED, window); // The game asked for full screen.
		}
		if (!ds->window_get_flag(DisplayServerEnums::WINDOW_FLAG_BORDERLESS, window)) {
			ds->window_set_flag(DisplayServerEnums::WINDOW_FLAG_BORDERLESS, true, window);
		}
		if (ds->window_get_flag(DisplayServerEnums::WINDOW_FLAG_ALWAYS_ON_TOP, window)) {
			ds->window_set_flag(DisplayServerEnums::WINDOW_FLAG_ALWAYS_ON_TOP, false, window);
		}
		const Vector2i parked = get_parked_window_position();
		const Vector2i position = ds->window_get_position(window);
		if (position.x > parked.x / 2 || position.y > parked.y / 2) {
			ds->window_set_position(parked, window); // The game moved its window back on screen.
		}
	}
	Input *input = Input::get_singleton();
	if (input && (!input->is_mouse_mode_override_enabled() || input->get_mouse_mode_override() != Input::MouseMode::MOUSE_MODE_VISIBLE)) {
		input->set_mouse_mode_override(Input::MouseMode::MOUSE_MODE_VISIBLE);
		input->set_mouse_mode_override_enabled(true);
	}
}

void AIVerifyRunner::_backstop_thread(void *p_userdata) {
	// Ends a run whose main thread is stuck (an endless loop in a script, a deadlock), which the frame-based ceiling
	// can't see: the run must always end and leave a results.json.
	const uint64_t budget = seconds_to_usec(state->options.max_seconds + CEILING_GRACE_SECONDS + HARD_KILL_GRACE_SECONDS);
	while (!state->stop_backstop.is_set()) {
		OS::get_singleton()->delay_usec(100000);
		const uint64_t first_frame = state->first_frame_usec.get();
		const uint64_t base = first_frame ? first_frame : state->start_usec + seconds_to_usec(BOOT_GRACE_SECONDS);
		if (OS::get_singleton()->get_ticks_usec() < base + budget || state->stop_backstop.is_set()) {
			continue;
		}
		state->engine_timeout = true;
		_write_fallback_results(true);
		OS::get_singleton()->print("AI verify: the main thread stopped responding; killing the process.\n");
		OS::get_singleton()->kill(OS::get_singleton()->get_process_id());
		return;
	}
}

void AIVerifyRunner::_write_fallback_results(bool p_engine_timeout) {
	MutexLock lock(state->results_mutex);
	if (FileAccess::exists(state->results_path)) {
		if (!p_engine_timeout) {
			return;
		}
		// The probe wrote its partial results when the engine ended the run; say why the run ended.
		Variant parsed = JSON::parse_string(FileAccess::get_file_as_string(state->results_path));
		if (parsed.get_type() != Variant::DICTIONARY) {
			return;
		}
		Dictionary results = parsed;
		Dictionary reports = results.get("reports", Dictionary());
		reports["_engine_timeout"] = true;
		results["reports"] = reports;
		Ref<FileAccess> f = FileAccess::open(state->results_path, FileAccess::WRITE);
		if (f.is_valid()) {
			f->store_string(JSON::stringify(results, "  "));
		}
		return;
	}

	Dictionary reports;
	reports["_engine_timeout"] = p_engine_timeout;
	reports["_probe_results_missing"] = true;
	if (state->probe_failed) {
		reports["_probe_failed_to_start"] = true;
	}
	Dictionary results;
	results["reports"] = reports;
	results["frames"] = Array();
	results["frame_warnings"] = Array();
	results["errors_seen"] = read_error_lines(state->errors_log_path);
	results["duration_ms"] = int64_t((OS::get_singleton()->get_ticks_usec() - state->start_usec) / 1000);
	results["finished"] = false;
	Ref<FileAccess> f = FileAccess::open(state->results_path, FileAccess::WRITE);
	if (f.is_valid()) {
		f->store_string(JSON::stringify(results, "  "));
	}
}

void AIVerifyRunner::shutdown() {
	if (!state) {
		return;
	}
	if (state->active) {
		state->stop_backstop.set();
		if (state->backstop.is_started()) {
			state->backstop.wait_to_finish();
		}
		_write_fallback_results(state->engine_timeout);
		if (state->logger) {
			state->logger->close(); // The OS owns and deletes the logger; it only stops writing here.
			state->logger = nullptr;
		}
		if (state->output_keeper) {
			memdelete(state->output_keeper);
			state->output_keeper = nullptr;
		}
	}
	memdelete(state);
	state = nullptr;
}
