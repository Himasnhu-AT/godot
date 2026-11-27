/**************************************************************************/
/*  temp_data_dir.h                                                       */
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

// Test helper (W5). Points ai_get_data_dir() at a fresh temporary folder for the lifetime of the object, then
// deletes the folder and restores the default. Keeps tests away from the real user data folder.

#include "../../core/ai_settings.h"

#include "core/io/dir_access.h"
#include "tests/test_utils.h"

class AITempDataDir {
	String path;

	static void _remove(const String &p_path) {
		if (p_path.is_empty() || !DirAccess::exists(p_path)) {
			return;
		}
		Ref<DirAccess> da = DirAccess::open(p_path);
		if (da.is_valid()) {
			da->erase_contents_recursive();
		}
		DirAccess::remove_absolute(p_path);
	}

public:
	explicit AITempDataDir(const String &p_name) {
		path = TestUtils::get_temp_path("ai_assistant_" + p_name);
		_remove(path);
		DirAccess::make_dir_recursive_absolute(path);
		ai_set_data_dir_override(path);
	}

	~AITempDataDir() {
		ai_set_data_dir_override(String());
		_remove(path);
	}

	String get_path() const { return path; }
};
