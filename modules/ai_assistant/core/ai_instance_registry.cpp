/**************************************************************************/
/*  ai_instance_registry.cpp                                              */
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

#include "ai_instance_registry.h"

#include "ai_settings.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/version.h"

#ifdef UNIX_ENABLED
#include <signal.h>

#include <cerrno>
#endif

String AIInstanceRegistry::get_instances_dir() {
	const String dir = ai_get_data_dir().path_join("instances");
	if (!DirAccess::exists(dir)) {
		DirAccess::make_dir_recursive_absolute(dir);
		// Owner-only: the entries hold bearer tokens.
		FileAccess::set_unix_permissions(dir, FileAccess::UNIX_READ_OWNER | FileAccess::UNIX_WRITE_OWNER | FileAccess::UNIX_EXECUTE_OWNER);
	}
	return dir;
}

String AIInstanceRegistry::normalize_project_path(const String &p_path) {
	String path = p_path.strip_edges();
	if (path.is_empty()) {
		return path;
	}
	path = path.replace_char('\\', '/').simplify_path();
	while (path.length() > 1 && path.ends_with("/")) {
		path = path.substr(0, path.length() - 1);
	}
	return path;
}

bool AIInstanceRegistry::is_pid_alive(int p_pid) {
	if (p_pid <= 0) {
		return false;
	}
	if (p_pid == OS::get_singleton()->get_process_id()) {
		return true;
	}
#ifdef UNIX_ENABLED
	return kill((pid_t)p_pid, 0) == 0 || errno == EPERM;
#else
	return true; // No cheap check here; the heartbeat age decides.
#endif
}

Error AIInstanceRegistry::_write_entry(const String &p_path, const Dictionary &p_entry) {
	const String text = JSON::stringify(p_entry, "\t");
	Error err = OK;
	{
		Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::WRITE, &err);
		ERR_FAIL_COND_V_MSG(f.is_null(), err, "Can't write the MCP instance file.");
		f->store_string(text);
	}
	// The directory is already owner-only; tighten the file too.
	FileAccess::set_unix_permissions(p_path, FileAccess::UNIX_READ_OWNER | FileAccess::UNIX_WRITE_OWNER);
	return OK;
}

struct AIInstanceNewestFirst {
	bool operator()(const Dictionary &p_a, const Dictionary &p_b) const {
		const int64_t a = p_a.get("startedUnix", p_a.get("heartbeatUnix", 0));
		const int64_t b = p_b.get("startedUnix", p_b.get("heartbeatUnix", 0));
		if (a != b) {
			return a > b;
		}
		return int64_t(p_a.get("heartbeatUnix", 0)) > int64_t(p_b.get("heartbeatUnix", 0));
	}
};

Vector<Dictionary> AIInstanceRegistry::list_live_instances(int64_t p_max_age_sec) {
	Vector<Dictionary> ret;
	const String dir = get_instances_dir();
	Ref<DirAccess> da = DirAccess::open(dir);
	if (da.is_null()) {
		return ret;
	}
	const int64_t now = (int64_t)OS::get_singleton()->get_unix_time();
	da->list_dir_begin();
	for (String name = da->get_next(); !name.is_empty(); name = da->get_next()) {
		if (da->current_is_dir() || !name.ends_with(".json")) {
			continue;
		}
		const String text = FileAccess::get_file_as_string(dir.path_join(name));
		const Variant parsed = JSON::parse_string(text);
		if (parsed.get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary d = parsed;
		if (int(d.get("schemaVersion", 0)) != SCHEMA_VERSION) {
			continue;
		}
		// JSON numbers come back as floats; normalize the integer fields.
		d["pid"] = int64_t(d.get("pid", 0));
		d["port"] = int64_t(d.get("port", 0));
		d["heartbeatUnix"] = int64_t(d.get("heartbeatUnix", 0));
		d["startedUnix"] = int64_t(d.get("startedUnix", d["heartbeatUnix"]));
		if (now - int64_t(d["heartbeatUnix"]) > p_max_age_sec) {
			continue;
		}
		if (!is_pid_alive(d["pid"])) {
			continue;
		}
		if (String(d.get("url", "")).is_empty() || String(d.get("token", "")).is_empty()) {
			continue;
		}
		ret.push_back(d);
	}
	da->list_dir_end();
	ret.sort_custom<AIInstanceNewestFirst>();
	return ret;
}

Dictionary AIInstanceRegistry::find_best_instance(const String &p_project_path) {
	const Vector<Dictionary> live = list_live_instances();
	if (live.is_empty()) {
		return Dictionary();
	}
	const String want = normalize_project_path(p_project_path);
	if (want.is_empty()) {
		return live[0];
	}
	for (const Dictionary &d : live) {
		if (normalize_project_path(d.get("projectPath", "")) == want) {
			return d;
		}
	}
	return Dictionary(); // Never another project's editor.
}

Error AIInstanceRegistry::register_self(int p_port, const String &p_token, const String &p_url) {
	const int pid = OS::get_singleton()->get_process_id();
	const int64_t now = (int64_t)OS::get_singleton()->get_unix_time();
	Dictionary d;
	d["schemaVersion"] = SCHEMA_VERSION;
	d["pid"] = pid;
	d["port"] = p_port;
	d["token"] = p_token;
	d["url"] = p_url;
	String project_path;
	String project_name;
	if (ProjectSettings::get_singleton()) {
		project_path = normalize_project_path(ProjectSettings::get_singleton()->get_resource_path());
		project_name = GLOBAL_GET("application/config/name");
	}
	d["projectPath"] = project_path;
	d["projectName"] = project_name;
	d["godotVersion"] = GODOT_VERSION_FULL_CONFIG;
	d["startedUnix"] = entry.is_empty() ? now : int64_t(entry.get("startedUnix", now));
	d["heartbeatUnix"] = now;

	const String path = get_instances_dir().path_join(itos(pid) + ".json");
	const Error err = _write_entry(path, d);
	if (err != OK) {
		return err;
	}
	entry = d;
	entry_path = path;
	return OK;
}

Error AIInstanceRegistry::refresh_heartbeat() {
	if (entry_path.is_empty()) {
		return ERR_UNCONFIGURED;
	}
	entry["heartbeatUnix"] = (int64_t)OS::get_singleton()->get_unix_time();
	return _write_entry(entry_path, entry);
}

void AIInstanceRegistry::unregister_self() {
	if (entry_path.is_empty()) {
		return;
	}
	if (FileAccess::exists(entry_path)) {
		DirAccess::remove_absolute(entry_path);
	}
	entry_path = String();
	entry = Dictionary();
}

AIInstanceRegistry::~AIInstanceRegistry() {
	unregister_self();
}
