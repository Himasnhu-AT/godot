/**************************************************************************/
/*  ai_tool_context.cpp                                                   */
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

#include "ai_tool_context.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "editor/editor_data.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_file_system.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

Node *AIEditorToolContext::test_scene_root = nullptr;
UndoRedo *AIEditorToolContext::test_undo_redo = nullptr;
Vector<ObjectID> AIEditorToolContext::test_selection;

void AIEditorToolContext::set_test_overrides(Node *p_scene_root, UndoRedo *p_undo_redo) {
	test_scene_root = p_scene_root;
	test_undo_redo = p_undo_redo;
	test_selection.clear();
}

bool AIEditorToolContext::has_editor() {
	return !is_test_mode() && EditorNode::get_singleton() != nullptr;
}

Node *AIEditorToolContext::get_scene_root() {
	if (is_test_mode()) {
		return test_scene_root;
	}
	return EditorNode::get_singleton() ? EditorNode::get_singleton()->get_edited_scene() : nullptr;
}

Node *AIEditorToolContext::find_node(const String &p_path, String *r_error) {
	Node *root = get_scene_root();
	if (!root) {
		if (r_error) {
			*r_error = "No scene is open in the editor.";
		}
		return nullptr;
	}
	String path = p_path.strip_edges();
	const String root_name = root->get_name();
	if (path.begins_with("/")) {
		// Absolute paths as the running game sees them: "/root/<scene root name>/...". In the editor the scene root
		// lives deep inside the editor's own tree, so they are resolved against the scene root, never the tree.
		const String absolute_root = "/root/" + root_name;
		if (path != absolute_root && !path.begins_with(absolute_root + "/")) {
			if (r_error) {
				*r_error = "Node not found in the edited scene: '" + p_path + "'. Absolute paths must start with '" + absolute_root + "/'; relative paths start at the scene root ('.' is the root).";
			}
			return nullptr;
		}
		path = path.substr(String("/root/").length());
	}
	if (path.is_empty() || path == "." || path == root_name) {
		return root;
	}
	const String root_prefix = root_name + "/";
	if (path.begins_with(root_prefix)) {
		path = path.substr(root_prefix.length());
	}
	Node *node = root->get_node_or_null(NodePath(path));
	// Paths like "../.." must not reach editor nodes outside the edited scene.
	if (!node || (node != root && !root->is_ancestor_of(node))) {
		if (r_error) {
			*r_error = "Node not found in the edited scene: '" + p_path + "'. Paths are relative to the scene root ('.' is the root).";
		}
		return nullptr;
	}
	return node;
}

String AIEditorToolContext::get_node_path(const Node *p_node) {
	Node *root = get_scene_root();
	if (!root || !p_node) {
		return String();
	}
	if (p_node == root) {
		return ".";
	}
	return String(root->get_path_to(p_node));
}

bool AIEditorToolContext::is_node_in_scene(const Node *p_node) {
	Node *root = get_scene_root();
	if (!root || !p_node) {
		return false;
	}
	if (p_node == root || p_node->get_owner() == root) {
		return true;
	}
	Node *owner = p_node->get_owner();
	return owner && root->is_editable_instance(owner) && is_node_in_scene(owner);
}

String AIEditorToolContext::check_node_editable(const Node *p_node, bool p_structural) {
	Node *root = get_scene_root();
	if (!root || !p_node || p_node == root) {
		return String();
	}
	const Node *owner = p_node->get_owner();
	// Same rules as the scene tree dock: nodes of an instanced scene can be edited only when the instance has
	// editable children, and even then they can't be renamed, moved or deleted (the scene file could not store it).
	if (p_structural ? owner == root : is_node_in_scene(p_node)) {
		return String();
	}
	const String path = get_node_path(p_node);
	if (!owner) {
		return "'" + path + "' is not saved with the scene (it has no owner), so it cannot be edited.";
	}
	const String scene = owner->get_scene_file_path().is_empty() ? String("an instanced scene") : "instanced scene " + owner->get_scene_file_path();
	if (is_node_in_scene(p_node)) {
		return "'" + path + "' is part of " + scene + "; it can be renamed, moved or deleted only in that scene.";
	}
	return "'" + path + "' is part of " + scene + "; make it editable (Editable Children) or edit that scene.";
}

void AIEditorToolContext::create_action(const String &p_name, Object *p_context) {
	const String name = "AI: " + p_name;
	if (test_undo_redo) {
		test_undo_redo->create_action(name);
		return;
	}
	Object *context = p_context ? p_context : (Object *)get_scene_root();
	EditorUndoRedoManager::get_singleton()->create_action(name, UndoRedo::MERGE_DISABLE, context);
}

void AIEditorToolContext::add_do_property(Object *p_object, const StringName &p_property, const Variant &p_value) {
	if (test_undo_redo) {
		test_undo_redo->add_do_property(p_object, p_property, p_value);
	} else {
		EditorUndoRedoManager::get_singleton()->add_do_property(p_object, p_property, p_value);
	}
}

void AIEditorToolContext::add_undo_property(Object *p_object, const StringName &p_property, const Variant &p_value) {
	if (test_undo_redo) {
		test_undo_redo->add_undo_property(p_object, p_property, p_value);
	} else {
		EditorUndoRedoManager::get_singleton()->add_undo_property(p_object, p_property, p_value);
	}
}

void AIEditorToolContext::add_do_reference(Object *p_object) {
	if (test_undo_redo) {
		test_undo_redo->add_do_reference(p_object);
	} else {
		EditorUndoRedoManager::get_singleton()->add_do_reference(p_object);
	}
}

void AIEditorToolContext::add_undo_reference(Object *p_object) {
	if (test_undo_redo) {
		test_undo_redo->add_undo_reference(p_object);
	} else {
		EditorUndoRedoManager::get_singleton()->add_undo_reference(p_object);
	}
}

void AIEditorToolContext::commit_action() {
	if (test_undo_redo) {
		test_undo_redo->commit_action();
	} else {
		EditorUndoRedoManager::get_singleton()->commit_action();
	}
}

Vector<Node *> AIEditorToolContext::get_selected_nodes() {
	Vector<Node *> ret;
	if (is_test_mode()) {
		for (const ObjectID &id : test_selection) {
			Node *node = ObjectDB::get_instance<Node>(id);
			if (node) {
				ret.push_back(node);
			}
		}
		return ret;
	}
	if (!EditorNode::get_singleton()) {
		return ret;
	}
	for (Node *node : EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list()) {
		ret.push_back(node);
	}
	return ret;
}

void AIEditorToolContext::set_selection(const Vector<Node *> &p_nodes) {
	if (is_test_mode()) {
		test_selection.clear();
		for (Node *node : p_nodes) {
			test_selection.push_back(node->get_instance_id());
		}
		return;
	}
	if (!EditorNode::get_singleton()) {
		return;
	}
	EditorSelection *selection = EditorNode::get_singleton()->get_editor_selection();
	selection->clear();
	for (Node *node : p_nodes) {
		selection->add_node(node);
	}
	if (p_nodes.size() == 1) {
		EditorNode::get_singleton()->edit_node(p_nodes[0]);
	}
}

String AIEditorToolContext::validate_res_path(const String &p_path, String &r_path) {
	String path = p_path.strip_edges().replace_char('\\', '/');
	if (!path.begins_with("res://")) {
		return "Path must start with res:// (got '" + p_path + "').";
	}
	Vector<String> parts;
	for (const String &part : path.substr(6).split("/", false)) {
		if (part == ".") {
			continue;
		}
		if (part == "..") {
			if (parts.is_empty()) {
				return "Path escapes the project: '" + p_path + "'.";
			}
			parts.remove_at(parts.size() - 1);
			continue;
		}
		if (part.contains(":")) {
			return "Invalid path component '" + part + "' in '" + p_path + "'.";
		}
		parts.push_back(part);
	}
	// Case-insensitive file systems (macOS, Windows) treat ".GODOT" as ".godot"; Windows also drops trailing dots.
	if (!parts.is_empty() && parts[0].to_lower().rstrip(". ") == ".godot") {
		return "Paths inside res://.godot/ are reserved for the editor.";
	}
	// The checks above are on the text only. A symbolic link inside the project can point anywhere, so refuse any
	// component that is a link: with none, the real path stays under the project folder.
	const String project_dir = ProjectSettings::get_singleton() ? ProjectSettings::get_singleton()->get_resource_path() : String();
	if (!project_dir.is_empty() && !parts.is_empty()) {
		Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
		String current = project_dir;
		for (int i = 0; i < parts.size(); i++) {
			current = current.path_join(parts[i]);
			if (da->is_link(current)) {
				return "'res://" + String("/").join(parts.slice(0, i + 1)) + "' is a symbolic link, which can point outside the project; use the real path inside the project.";
			}
			if (!da->file_exists(current) && !da->dir_exists(current)) {
				break; // Nothing deeper exists yet.
			}
		}
	}
	r_path = "res://" + String("/").join(parts);
	return String();
}

void AIEditorToolContext::notify_file_changed(const String &p_path) {
	if (!has_editor() || !EditorFileSystem::get_singleton()) {
		return;
	}
	EditorFileSystem *efs = EditorFileSystem::get_singleton();
	if (efs->get_filesystem_path(p_path.get_base_dir())) {
		efs->update_file(p_path);
	} else {
		efs->scan_changes();
	}
}
