/**************************************************************************/
/*  ai_conversation.cpp                                                   */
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

#include "ai_conversation.h"

#include "../core/ai_settings.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/math/random_number_generator.h"
#include "core/os/time.h"

static double _now() {
	return Time::get_singleton()->get_unix_time_from_system();
}

bool AIConversation::is_valid_id(const String &p_id) {
	if (p_id.is_empty() || p_id.length() > 64) {
		return false;
	}
	for (int i = 0; i < p_id.length(); i++) {
		const char32_t c = p_id[i];
		if (!(is_ascii_alphanumeric_char(c) || c == '-' || c == '_')) {
			return false;
		}
	}
	return true;
}

String AIConversation::generate_id() {
	Ref<RandomNumberGenerator> rng;
	rng.instantiate();
	rng->randomize();
	const uint64_t msec = (uint64_t)(_now() * 1000.0);
	return String::num_uint64(msec) + "-" + String::num_uint64(rng->randi(), 16).lpad(8, "0");
}

String AIConversation::get_project_hash() {
	String path;
	if (ProjectSettings::get_singleton()) {
		path = ProjectSettings::get_singleton()->get_resource_path();
	}
	if (path.is_empty()) {
		return "default";
	}
	return path.md5_text().substr(0, 16);
}

String AIConversation::get_conversations_dir(const String &p_project_hash) {
	const String hash = p_project_hash.is_empty() ? get_project_hash() : p_project_hash;
	return ai_get_data_dir().path_join("conversations").path_join(hash);
}

String AIConversation::_title_from_text(const String &p_text) {
	const Vector<String> lines = p_text.split("\n", false);
	for (const String &line : lines) {
		const String stripped = line.strip_edges();
		if (stripped.is_empty()) {
			continue;
		}
		if (stripped.length() > TITLE_MAX_LENGTH) {
			return stripped.substr(0, TITLE_MAX_LENGTH - 3).strip_edges() + "...";
		}
		return stripped;
	}
	return String();
}

void AIConversation::add_message(const AIMessage &p_message) {
	messages.push_back(p_message);
	if (title.is_empty() && p_message.role == AIMessage::ROLE_USER) {
		title = _title_from_text(p_message.get_text());
	}
	updated_time = _now();
}

void AIConversation::clear_messages() {
	messages.clear();
	title = String();
	usage.clear();
	updated_time = _now();
}

void AIConversation::add_usage(const Dictionary &p_usage) {
	for (const KeyValue<Variant, Variant> &kv : p_usage) {
		const Variant::Type t = kv.value.get_type();
		if (t != Variant::INT && t != Variant::FLOAT) {
			continue;
		}
		const int64_t prev = usage.get(kv.key, 0);
		usage[kv.key] = prev + int64_t(kv.value);
	}
}

Dictionary AIConversation::to_dict() const {
	Dictionary d;
	d["version"] = 1;
	d["id"] = id;
	d["title"] = title;
	d["created"] = created_time;
	d["updated"] = updated_time;
	d["provider"] = provider_id;
	d["model"] = model;
	d["usage"] = usage;
	Array arr;
	for (const AIMessage &m : messages) {
		arr.push_back(m.to_dict());
	}
	d["messages"] = arr;
	return d;
}

Error AIConversation::from_dict(const Dictionary &p_dict) {
	const String new_id = p_dict.get("id", String());
	ERR_FAIL_COND_V_MSG(!is_valid_id(new_id), ERR_INVALID_DATA, "Invalid AI conversation id.");
	id = new_id;
	title = p_dict.get("title", String());
	created_time = p_dict.get("created", 0.0);
	updated_time = p_dict.get("updated", 0.0);
	provider_id = p_dict.get("provider", String());
	model = p_dict.get("model", String());
	usage.clear();
	const Dictionary u = p_dict.get("usage", Dictionary());
	for (const KeyValue<Variant, Variant> &kv : u) {
		usage[kv.key] = int64_t(kv.value); // JSON numbers come back as floats.
	}
	messages.clear();
	const Array arr = p_dict.get("messages", Array());
	for (int i = 0; i < arr.size(); i++) {
		if (arr[i].get_type() == Variant::DICTIONARY) {
			messages.push_back(AIMessage::from_dict(arr[i]));
		}
	}
	return OK;
}

Error AIConversation::save(const String &p_project_hash) const {
	ERR_FAIL_COND_V(!is_valid_id(id), ERR_INVALID_DATA);
	const String dir = get_conversations_dir(p_project_hash);
	if (!DirAccess::exists(dir)) {
		const Error err = DirAccess::make_dir_recursive_absolute(dir);
		ERR_FAIL_COND_V_MSG(err != OK, err, "Could not create the AI conversations folder.");
	}
	const String path = dir.path_join(id + ".json");
	// Owner-only, like the credentials: conversations can hold code and project details. FileAccess writes to a
	// temporary file that takes the permissions of the existing one, so restrict the file while it is empty.
	const BitField<FileAccess::UnixPermissionFlags> owner_rw = FileAccess::UNIX_READ_OWNER | FileAccess::UNIX_WRITE_OWNER;
	Error err = OK;
	if (!FileAccess::exists(path)) {
		Ref<FileAccess> empty = FileAccess::open(path, FileAccess::WRITE, &err);
		ERR_FAIL_COND_V_MSG(empty.is_null(), err, "Could not save AI conversation.");
	}
	FileAccess::set_unix_permissions(path, owner_rw);
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE, &err);
	ERR_FAIL_COND_V_MSG(f.is_null(), err, "Could not save AI conversation.");
	f->store_string(JSON::stringify(to_dict(), "\t", false));
	f.unref();
	FileAccess::set_unix_permissions(path, owner_rw);
	return OK;
}

Ref<AIConversation> AIConversation::load(const String &p_id, const String &p_project_hash) {
	ERR_FAIL_COND_V(!is_valid_id(p_id), Ref<AIConversation>());
	const String path = get_conversations_dir(p_project_hash).path_join(p_id + ".json");
	if (!FileAccess::exists(path)) {
		return Ref<AIConversation>();
	}
	const String text = FileAccess::get_file_as_string(path);
	const Variant parsed = JSON::parse_string(text);
	if (parsed.get_type() != Variant::DICTIONARY) {
		return Ref<AIConversation>();
	}
	Ref<AIConversation> conv;
	conv.instantiate();
	if (conv->from_dict(parsed) != OK || conv->id != p_id) {
		return Ref<AIConversation>();
	}
	return conv;
}

Error AIConversation::remove(const String &p_id, const String &p_project_hash) {
	ERR_FAIL_COND_V(!is_valid_id(p_id), ERR_INVALID_PARAMETER);
	const String path = get_conversations_dir(p_project_hash).path_join(p_id + ".json");
	if (!FileAccess::exists(path)) {
		return ERR_FILE_NOT_FOUND;
	}
	return DirAccess::remove_absolute(path);
}

struct _AIConversationEntrySort {
	bool operator()(const Dictionary &p_a, const Dictionary &p_b) const {
		return double(p_a["updated"]) > double(p_b["updated"]);
	}
};

Array AIConversation::list_conversations(const String &p_project_hash) {
	const String dir = get_conversations_dir(p_project_hash);
	Vector<Dictionary> entries;
	if (DirAccess::exists(dir)) {
		const PackedStringArray files = DirAccess::get_files_at(dir);
		for (const String &file : files) {
			if (file.get_extension() != "json" || !is_valid_id(file.get_basename())) {
				continue;
			}
			const Variant parsed = JSON::parse_string(FileAccess::get_file_as_string(dir.path_join(file)));
			if (parsed.get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary d = parsed;
			if (String(d.get("id", String())) != file.get_basename()) {
				continue;
			}
			Dictionary entry;
			entry["id"] = d["id"];
			entry["title"] = d.get("title", String());
			entry["updated"] = d.get("updated", 0.0);
			entry["provider"] = d.get("provider", String());
			entry["model"] = d.get("model", String());
			entry["message_count"] = Array(d.get("messages", Array())).size();
			entries.push_back(entry);
		}
	}
	entries.sort_custom<_AIConversationEntrySort>();
	Array ret;
	for (const Dictionary &e : entries) {
		ret.push_back(e);
	}
	return ret;
}

AIConversation::AIConversation() {
	id = generate_id();
	created_time = _now();
	updated_time = created_time;
}
