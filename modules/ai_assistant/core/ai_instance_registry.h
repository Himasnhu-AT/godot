/**************************************************************************/
/*  ai_instance_registry.h                                                */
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

// Owned by W3. Each editor that runs the MCP server writes <ai_get_data_dir()>/instances/<pid>.json (mode 0600):
//   { schemaVersion: 1, pid, port, token, url, projectPath, projectName, godotVersion, startedUnix, heartbeatUnix }
// so that "godot --mcp-stdio" (and other local tools) can find a running editor and its token.

#include "core/string/ustring.h"
#include "core/variant/dictionary.h"

class AIInstanceRegistry {
	String entry_path;
	Dictionary entry;

	static Error _write_entry(const String &p_path, const Dictionary &p_entry);

public:
	static constexpr int SCHEMA_VERSION = 1;
	static constexpr int64_t STALE_AFTER_SEC = 60;
	static constexpr uint64_t HEARTBEAT_INTERVAL_USEC = 10 * 1000000ULL;

	static String get_instances_dir();
	// Normalized absolute project path (no trailing slash), as stored in "projectPath".
	static String normalize_project_path(const String &p_path);
	static bool is_pid_alive(int p_pid);
	// Live entries (fresh heartbeat, running pid), newest first.
	static Vector<Dictionary> list_live_instances(int64_t p_max_age_sec = STALE_AFTER_SEC);
	// The live instance for p_project_path (empty Dictionary when none has it open). With an empty path, the newest
	// live instance.
	static Dictionary find_best_instance(const String &p_project_path);

	// This process's entry.
	Error register_self(int p_port, const String &p_token, const String &p_url);
	Error refresh_heartbeat();
	void unregister_self();
	bool is_registered() const { return !entry_path.is_empty(); }
	String get_entry_path() const { return entry_path; }

	~AIInstanceRegistry();
};
