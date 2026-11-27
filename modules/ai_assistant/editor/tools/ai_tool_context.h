/**************************************************************************/
/*  ai_tool_context.h                                                     */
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

// Owned by W2. Everything an editor tool needs from the editor (edited scene root, undo/redo, selection,
// filesystem) goes through AIEditorToolContext, so tools also run in unit tests, where there is no EditorNode:
// tests install a scene root and a standalone UndoRedo with set_test_overrides().

#include "core/object/undo_redo.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "editor/editor_undo_redo_manager.h"

class Node;

class AIEditorToolContext {
	static Node *test_scene_root;
	static UndoRedo *test_undo_redo;
	static Vector<ObjectID> test_selection;

public:
	// Tests only. Both null restores the editor behavior.
	static void set_test_overrides(Node *p_scene_root, UndoRedo *p_undo_redo);
	static bool is_test_mode() { return test_undo_redo != nullptr; }
	// True when the full editor (EditorNode) is running.
	static bool has_editor();

	static Node *get_scene_root();
	// Resolves a node path relative to the scene root. "." or "" is the root itself; a path may also start
	// with the root's name ("Main/Player") or be absolute as in the running game ("/root/Main/Player", where
	// "Main" must be the scene root's name).
	static Node *find_node(const String &p_path, String *r_error = nullptr);
	// Path of p_node relative to the scene root ("." for the root).
	static String get_node_path(const Node *p_node);
	// Whether p_node is saved with the edited scene (the root, or owned by it or by an editable instance).
	static bool is_node_in_scene(const Node *p_node);
	// Empty when tools may change p_node, otherwise a message for the model. Nodes of an instanced scene are editable
	// only with Editable Children; p_structural (rename, move, delete) also refuses those, as the editor does.
	static String check_node_editable(const Node *p_node, bool p_structural = false);

	// Undo/redo. Action names get the "AI: " prefix. p_context selects the history (scene or global).
	static void create_action(const String &p_name, Object *p_context = nullptr);
	template <typename... VarArgs>
	static void add_do_method(Object *p_object, const StringName &p_method, VarArgs... p_args) {
		if (test_undo_redo) {
			test_undo_redo->add_do_method(Callable(p_object, p_method).bind(p_args...));
		} else {
			EditorUndoRedoManager::get_singleton()->add_do_method(p_object, p_method, p_args...);
		}
	}
	template <typename... VarArgs>
	static void add_undo_method(Object *p_object, const StringName &p_method, VarArgs... p_args) {
		if (test_undo_redo) {
			test_undo_redo->add_undo_method(Callable(p_object, p_method).bind(p_args...));
		} else {
			EditorUndoRedoManager::get_singleton()->add_undo_method(p_object, p_method, p_args...);
		}
	}
	static void add_do_property(Object *p_object, const StringName &p_property, const Variant &p_value);
	static void add_undo_property(Object *p_object, const StringName &p_property, const Variant &p_value);
	static void add_do_reference(Object *p_object);
	static void add_undo_reference(Object *p_object);
	static void commit_action();

	static Vector<Node *> get_selected_nodes();
	static void set_selection(const Vector<Node *> &p_nodes);

	// Paths. Accepts only "res://" paths that stay inside the project and outside "res://.godot/" (any case), and
	// none of whose existing components is a symbolic link. On success
	// r_path is the normalized path ("res://a/b.gd"). An empty string means the path is acceptable.
	static String validate_res_path(const String &p_path, String &r_path);
	// Tells the editor's filesystem dock that p_path changed (no-op without the editor).
	static void notify_file_changed(const String &p_path);
};
