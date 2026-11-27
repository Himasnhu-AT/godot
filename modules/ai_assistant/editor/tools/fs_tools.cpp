/**************************************************************************/
/*  fs_tools.cpp                                                          */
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

#include "ai_function_tool.h"
#include "ai_tool_context.h"
#include "ai_variant_json.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"

static constexpr int MAX_LIST_ENTRIES = 500;
static constexpr int MAX_LIST_DEPTH = 12;
static constexpr int64_t MAX_READ_BYTES = 4 * 1024 * 1024;
static constexpr int64_t MAX_WRITE_BYTES = 1024 * 1024;
static constexpr int DEFAULT_READ_LINES = 400;
static constexpr int MAX_READ_LINES = 2000;
static constexpr int MAX_LINE_LENGTH = 2000;

// fs_list

struct ListWalk {
	Array entries;
	String text;
	bool truncated = false;
};

static void _list_dir(const String &p_dir, const String &p_pattern, bool p_recursive, int p_depth, ListWalk &r_walk) {
	Ref<DirAccess> da = DirAccess::open(p_dir);
	if (da.is_null()) {
		return;
	}
	da->set_include_hidden(false);
	da->set_include_navigational(false);
	PackedStringArray dirs = da->get_directories();
	PackedStringArray files = da->get_files();
	dirs.sort();
	files.sort();
	for (const String &dir : dirs) {
		// Symbolic links can point outside the project (validate_res_path refuses them too).
		if (dir.begins_with(".") || da->is_link(dir)) {
			continue;
		}
		const String path = p_dir.path_join(dir);
		if (p_pattern.is_empty() || dir.matchn(p_pattern)) {
			if (r_walk.entries.size() >= MAX_LIST_ENTRIES) {
				r_walk.truncated = true;
				return;
			}
			Dictionary e;
			e["path"] = path + "/";
			e["type"] = "dir";
			r_walk.entries.push_back(e);
			r_walk.text += path + "/\n";
		}
		if (p_recursive && p_depth < MAX_LIST_DEPTH) {
			_list_dir(path, p_pattern, p_recursive, p_depth + 1, r_walk);
			if (r_walk.truncated) {
				return;
			}
		}
	}
	for (const String &file : files) {
		const String ext = file.get_extension().to_lower();
		if (file.begins_with(".") || ext == "import" || ext == "uid" || da->is_link(file)) {
			continue;
		}
		if (!p_pattern.is_empty() && !file.matchn(p_pattern)) {
			continue;
		}
		if (r_walk.entries.size() >= MAX_LIST_ENTRIES) {
			r_walk.truncated = true;
			return;
		}
		const String path = p_dir.path_join(file);
		Dictionary e;
		e["path"] = path;
		e["type"] = "file";
		e["size"] = FileAccess::get_size(path);
		r_walk.entries.push_back(e);
		r_walk.text += path + "\n";
	}
}

static AIToolResult _fs_list(const Dictionary &p_args) {
	String dir;
	const String err = AIEditorToolContext::validate_res_path(ai_arg_string(p_args, "dir", "res://"), dir);
	if (!err.is_empty()) {
		return AIToolResult::error(err);
	}
	if (!DirAccess::exists(dir)) {
		return AIToolResult::error("Directory not found: '" + dir + "'.");
	}
	ListWalk walk;
	_list_dir(dir, ai_arg_string(p_args, "pattern"), ai_arg_bool(p_args, "recursive", false), 0, walk);
	Dictionary d;
	d["dir"] = dir;
	d["entries"] = walk.entries;
	d["truncated"] = walk.truncated;
	String header = vformat("%d entries in %s%s:\n", walk.entries.size(), dir, walk.truncated ? " (truncated, narrow the pattern)" : "");
	return AIToolResult::ok(header + walk.text, d);
}

// fs_read_file

static AIToolResult _fs_read_file(const Dictionary &p_args) {
	String path;
	const String err = AIEditorToolContext::validate_res_path(ai_arg_string(p_args, "path"), path);
	if (!err.is_empty()) {
		return AIToolResult::error(err);
	}
	if (!FileAccess::exists(path)) {
		return AIToolResult::error("File not found: '" + path + "'.");
	}
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::READ);
	if (f.is_null()) {
		return AIToolResult::error("Cannot open '" + path + "'.");
	}
	if (int64_t(f->get_length()) > MAX_READ_BYTES) {
		return AIToolResult::error(vformat("'%s' is larger than %d bytes; it is not a text file the agent should read.", path, MAX_READ_BYTES));
	}
	const Vector<uint8_t> bytes = f->get_buffer(f->get_length());
	for (int i = 0; i < MIN(bytes.size(), 8192); i++) {
		if (bytes[i] == 0) {
			return AIToolResult::error("'" + path + "' is a binary file.");
		}
	}
	String content;
	content.append_utf8((const char *)bytes.ptr(), bytes.size());
	const Vector<String> lines = content.split("\n");
	const int offset = MAX(1, int(ai_arg_int(p_args, "offset", 1)));
	const int limit = CLAMP(int(ai_arg_int(p_args, "limit", DEFAULT_READ_LINES)), 1, MAX_READ_LINES);
	const int total = (lines.size() > 0 && lines[lines.size() - 1].is_empty()) ? lines.size() - 1 : lines.size();
	const int end = MIN(total, offset - 1 + limit);
	String text;
	for (int i = offset - 1; i < end; i++) {
		String line = lines[i].trim_suffix("\r");
		if (line.length() > MAX_LINE_LENGTH) {
			line = line.substr(0, MAX_LINE_LENGTH) + " [line truncated]";
		}
		text += vformat("%6d\t%s\n", i + 1, line);
	}
	Dictionary d;
	d["path"] = path;
	d["total_lines"] = total;
	d["start_line"] = offset;
	d["end_line"] = end;
	String header = vformat("%s, lines %d-%d of %d", path, offset, end, total);
	if (end < total) {
		header += vformat(" (more: offset=%d)", end + 1);
	}
	return AIToolResult::ok(header + ":\n" + text, d);
}

// fs_write_file

static AIToolResult _fs_write_file(const Dictionary &p_args) {
	String path;
	const String err = AIEditorToolContext::validate_res_path(ai_arg_string(p_args, "path"), path);
	if (!err.is_empty()) {
		return AIToolResult::error(err);
	}
	if (path == "res://" || path.ends_with("/")) {
		return AIToolResult::error("'path' must name a file.");
	}
	if (path == "res://project.godot") {
		return AIToolResult::error("Use project_set_setting to change project settings.");
	}
	const String ext = path.get_extension().to_lower();
	if (ext == "import" || ext == "uid") {
		return AIToolResult::error("." + ext + " files are managed by the editor.");
	}
	const String content = ai_arg_string(p_args, "content");
	const CharString utf8 = content.utf8();
	if (utf8.length() > MAX_WRITE_BYTES) {
		return AIToolResult::error(vformat("Content is larger than %d bytes.", MAX_WRITE_BYTES));
	}
	const bool existed = FileAccess::exists(path);
	const String dir = path.get_base_dir();
	if (!DirAccess::exists(dir)) {
		const Error dir_err = DirAccess::make_dir_recursive_absolute(ProjectSettings::get_singleton()->globalize_path(dir));
		if (dir_err != OK) {
			return AIToolResult::error("Cannot create directory '" + dir + "'.");
		}
	}
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
	if (f.is_null()) {
		return AIToolResult::error("Cannot write '" + path + "'.");
	}
	f->store_buffer((const uint8_t *)utf8.get_data(), utf8.length());
	f.unref();
	AIEditorToolContext::notify_file_changed(path);
	Dictionary d;
	d["path"] = path;
	d["bytes"] = utf8.length();
	d["created"] = !existed;
	return AIToolResult::ok(vformat("%s %s (%d bytes).", existed ? "Overwrote" : "Created", path, utf8.length()), d);
}

// project_set_setting

static AIToolResult _project_set_setting(const Dictionary &p_args) {
	const String name = ai_arg_string(p_args, "name").strip_edges();
	if (name.is_empty() || !name.contains("/") || name.begins_with("/") || name.contains("..")) {
		return AIToolResult::error("'name' must be a setting path like 'application/config/name'.");
	}
	// Autoloads and editor plugins run code; editor overrides and ai_assistant/* would change the user's editor
	// settings (and could undo the approval policy). Only the user may change them, in the editor.
	const String lower = name.to_lower();
	static const char *refused_prefixes[] = { "autoload/", "editor_plugins/", "editor_overrides/", "ai_assistant/" };
	for (const char *prefix : refused_prefixes) {
		if (lower.begins_with(prefix)) {
			return AIToolResult::error("Refused: '" + name + "' can only be changed by the user (settings under '" + String(prefix) + "' run code or change editor settings).");
		}
	}
	ProjectSettings *ps = ProjectSettings::get_singleton();
	const Variant json = p_args.get("value", Variant());
	Variant value = json;
	PropertyInfo info;
	if (ps->has_setting(name) && ai_get_property_info(ps, name, info)) {
		const String err = ai_json_to_variant(json, info.type, info.hint, info.hint_string, value);
		if (!err.is_empty()) {
			return AIToolResult::error("Invalid value for '" + name + "': " + err + ".");
		}
	}
	const Variant old_value = ps->has_setting(name) ? ps->get_setting(name) : Variant();
	ps->set_setting(name, value);
	const Error save_err = ps->save();
	if (save_err != OK) {
		return AIToolResult::error("Failed to save project.godot: " + String(error_names[save_err]) + ".");
	}
	Dictionary d;
	d["name"] = name;
	d["value"] = ai_variant_to_json(ps->get_setting(name));
	d["previous"] = ai_variant_to_json(old_value);
	return ai_ok_with_json("Set project setting '" + name + "'. Some settings take effect after restarting the editor or the game.", d);
}

void ai_append_fs_tools(Vector<Ref<AITool>> &r_tools) {
	{
		Dictionary props;
		props["dir"] = ai_prop("string", "res:// directory (default res://).");
		props["pattern"] = ai_prop("string", "Optional glob on file names, e.g. *.gd or player*.");
		props["recursive"] = ai_prop("boolean", "List subdirectories too (default false).");
		r_tools.push_back(AIFunctionTool::create("fs_list", "Lists files and directories in the project (res://).",
				AITool::make_schema(props), AIRisk::READ, &_fs_list));
	}
	{
		Dictionary props;
		props["path"] = ai_prop("string", "res:// path of a text file.");
		props["offset"] = ai_prop("integer", "First line to read, 1-based (default 1).");
		props["limit"] = ai_prop("integer", "Maximum number of lines (default 400, max 2000).");
		r_tools.push_back(AIFunctionTool::create("fs_read_file", "Reads a text file of the project, with line numbers.",
				AITool::make_schema(props, { "path" }), AIRisk::READ, &_fs_read_file));
	}
	{
		Dictionary props;
		props["path"] = ai_prop("string", "res:// path of the file. Missing directories are created.");
		props["content"] = ai_prop("string", "Full new content of the file (UTF-8 text).");
		r_tools.push_back(AIFunctionTool::create("fs_write_file", "Creates or overwrites a text file in the project. Not undoable.",
				AITool::make_schema(props, { "path", "content" }), AIRisk::WRITE_FS, &_fs_write_file));
	}
	{
		Dictionary props;
		props["name"] = ai_prop("string", "Setting path, e.g. application/run/main_scene or display/window/size/viewport_width.");
		Dictionary value;
		value["description"] = "New value as JSON (converted to the setting's type).";
		props["value"] = value;
		r_tools.push_back(AIFunctionTool::create("project_set_setting", "Changes a project setting and saves project.godot.",
				AITool::make_schema(props, { "name", "value" }), AIRisk::WRITE_FS, &_project_set_setting));
	}
}
