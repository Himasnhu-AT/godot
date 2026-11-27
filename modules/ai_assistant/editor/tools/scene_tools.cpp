/**************************************************************************/
/*  scene_tools.cpp                                                       */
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

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "scene/main/node.h"
#include "scene/resources/packed_scene.h"

static constexpr int MAX_TREE_NODES = 500;

static bool _is_scene_path(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	return ext == "tscn" || ext == "scn";
}

// editor_get_state

static AIToolResult _editor_get_state(const Dictionary &p_args) {
	Dictionary d;
	d["project_name"] = GLOBAL_GET("application/config/name");
	d["project_path"] = ProjectSettings::get_singleton()->get_resource_path();
	d["godot_version"] = Engine::get_singleton()->get_version_info()["string"];
	d["main_scene"] = GLOBAL_GET("application/run/main_scene");

	Node *root = AIEditorToolContext::get_scene_root();
	d["edited_scene"] = root ? root->get_scene_file_path() : String();
	if (root) {
		Dictionary root_info;
		root_info["name"] = root->get_name();
		root_info["type"] = root->get_class();
		d["edited_scene_root"] = root_info;
	}

	Array open_scenes;
	if (AIEditorToolContext::has_editor()) {
		for (const String &path : EditorInterface::get_singleton()->get_open_scenes()) {
			open_scenes.push_back(path);
		}
	} else if (root) {
		open_scenes.push_back(root->get_scene_file_path());
	}
	d["open_scenes"] = open_scenes;

	Array selection;
	for (Node *node : AIEditorToolContext::get_selected_nodes()) {
		selection.push_back(AIEditorToolContext::get_node_path(node));
	}
	d["selection"] = selection;
	d["is_game_running"] = AIEditorToolContext::has_editor() && EditorInterface::get_singleton()->is_playing_scene();

	String text = vformat("Project '%s' (%s), Godot %s.", d["project_name"], d["project_path"], d["godot_version"]);
	text += root ? vformat(" Editing %s (root %s: %s).", root->get_scene_file_path().is_empty() ? String("an unsaved scene") : root->get_scene_file_path(), root->get_name(), root->get_class()) : String(" No scene is open.");
	return ai_ok_with_json(text, d);
}

// scene_get_tree

struct TreeWalk {
	Array nodes;
	String text;
	int count = 0;
	bool truncated = false;
};

static void _walk_node(Node *p_node, int p_depth, int p_max_depth, TreeWalk &r_walk) {
	if (r_walk.count >= MAX_TREE_NODES) {
		r_walk.truncated = true;
		return;
	}
	r_walk.count++;
	Node *root = AIEditorToolContext::get_scene_root();
	const bool is_instance = p_node != root && !p_node->get_scene_file_path().is_empty();
	const bool descend = !is_instance || root->is_editable_instance(p_node);

	Vector<Node *> children;
	for (int i = 0; i < p_node->get_child_count(); i++) {
		Node *child = p_node->get_child(i);
		if (descend && AIEditorToolContext::is_node_in_scene(child)) {
			children.push_back(child);
		}
	}

	Dictionary entry;
	entry["name"] = p_node->get_name();
	entry["type"] = p_node->get_class();
	entry["path"] = AIEditorToolContext::get_node_path(p_node);
	entry["depth"] = p_depth;
	entry["children"] = children.size();
	String line = String("  ").repeat(p_depth) + String(p_node->get_name()) + " (" + p_node->get_class() + ")";
	Ref<Resource> script = p_node->get_script();
	if (script.is_valid()) {
		entry["script"] = script->get_path();
		line += " script=" + script->get_path();
	}
	if (is_instance) {
		entry["instance"] = p_node->get_scene_file_path();
		line += " instance=" + p_node->get_scene_file_path();
	}
	if (p_depth >= p_max_depth && !children.is_empty()) {
		line += vformat(" [+%d children]", children.size());
	}
	r_walk.nodes.push_back(entry);
	r_walk.text += line + "\n";
	if (p_depth >= p_max_depth) {
		return;
	}
	for (Node *child : children) {
		_walk_node(child, p_depth + 1, p_max_depth, r_walk);
	}
}

// SceneState paths look like "./A/B"; tools use "A/B" (and "." for the root).
static String _state_path(const Ref<SceneState> &p_state, int p_idx, bool p_for_parent = false) {
	const String path = String(p_state->get_node_path(p_idx, p_for_parent));
	return path.begins_with("./") ? path.substr(2) : path;
}

static AIToolResult _tree_from_packed_scene(const String &p_path, const String &p_root, int p_max_depth) {
	String path;
	const String err = AIEditorToolContext::validate_res_path(p_path, path);
	if (!err.is_empty()) {
		return AIToolResult::error(err);
	}
	if (!_is_scene_path(path) || !ResourceLoader::exists(path)) {
		return AIToolResult::error("Scene not found: '" + path + "'.");
	}
	Ref<PackedScene> scene = ResourceLoader::load(path, "PackedScene");
	if (scene.is_null()) {
		return AIToolResult::error("Failed to load scene '" + path + "'.");
	}
	// Read the scene's state instead of instancing it: no script code runs.
	Ref<SceneState> state = scene->get_state();
	const String base = (p_root.is_empty() || p_root == ".") ? String(".") : p_root.trim_prefix("./");
	TreeWalk walk;
	const int base_depth = base == "." ? 0 : base.get_slice_count("/");
	for (int i = 0; i < state->get_node_count(); i++) {
		const String node_path = _state_path(state, i);
		if (base != "." && node_path != base && !node_path.begins_with(base + "/")) {
			continue;
		}
		const int depth = (node_path == "." ? 0 : node_path.get_slice_count("/")) - base_depth;
		if (depth > p_max_depth) {
			continue;
		}
		if (walk.count >= MAX_TREE_NODES) {
			walk.truncated = true;
			break;
		}
		walk.count++;
		int children = 0;
		for (int j = 0; j < state->get_node_count(); j++) {
			if (j != i && _state_path(state, j, true) == node_path) {
				children++;
			}
		}
		Dictionary entry;
		String type = state->get_node_type(i);
		Ref<PackedScene> instance = state->get_node_instance(i);
		entry["name"] = state->get_node_name(i);
		entry["path"] = node_path;
		entry["depth"] = depth;
		entry["children"] = children;
		String line = String("  ").repeat(depth) + String(state->get_node_name(i));
		if (!type.is_empty()) {
			entry["type"] = type;
			line += " (" + type + ")";
		}
		if (instance.is_valid()) {
			entry["instance"] = instance->get_path();
			line += " instance=" + instance->get_path();
		}
		for (int p = 0; p < state->get_node_property_count(i); p++) {
			if (state->get_node_property_name(i, p) == CoreStringName(script)) {
				Ref<Resource> script = state->get_node_property_value(i, p);
				if (script.is_valid()) {
					entry["script"] = script->get_path();
					line += " script=" + script->get_path();
				}
			}
		}
		walk.nodes.push_back(entry);
		walk.text += line + "\n";
	}
	if (walk.count == 0) {
		return AIToolResult::error("No node '" + p_root + "' in " + path + ".");
	}
	Dictionary d;
	d["scene"] = path;
	d["nodes"] = walk.nodes;
	d["truncated"] = walk.truncated;
	return AIToolResult::ok(vformat("Scene %s (%d nodes%s, read from file):\n", path, walk.count, walk.truncated ? ", truncated" : "") + walk.text, d);
}

static AIToolResult _scene_get_tree(const Dictionary &p_args) {
	const int max_depth = CLAMP(ai_arg_int(p_args, "max_depth", 8), 0, 64);
	const String scene_path = ai_arg_string(p_args, "scene_path");
	const String root_path = ai_arg_string(p_args, "root", ".");
	Node *root = AIEditorToolContext::get_scene_root();
	if (!scene_path.is_empty() && (!root || root->get_scene_file_path() != scene_path)) {
		return _tree_from_packed_scene(scene_path, root_path, max_depth);
	}
	String err;
	Node *start = AIEditorToolContext::find_node(root_path, &err);
	if (!start) {
		return AIToolResult::error(err);
	}
	TreeWalk walk;
	_walk_node(start, 0, max_depth, walk);
	Dictionary d;
	d["scene"] = root->get_scene_file_path();
	d["nodes"] = walk.nodes;
	d["truncated"] = walk.truncated;
	const String scene_name = root->get_scene_file_path().is_empty() ? String("(unsaved scene)") : root->get_scene_file_path();
	return AIToolResult::ok(vformat("Scene %s (%d nodes%s):\n", scene_name, walk.count, walk.truncated ? ", truncated" : "") + walk.text, d);
}

// scene_open / scene_save

static AIToolResult _scene_open(const Dictionary &p_args) {
	if (!AIEditorToolContext::has_editor()) {
		return AIToolResult::error("Opening scenes needs the editor.");
	}
	String path;
	const String err = AIEditorToolContext::validate_res_path(ai_arg_string(p_args, "path"), path);
	if (!err.is_empty()) {
		return AIToolResult::error(err);
	}
	if (!_is_scene_path(path) || !ResourceLoader::exists(path)) {
		return AIToolResult::error("Scene not found: '" + path + "'.");
	}
	const Error load_err = EditorNode::get_singleton()->load_scene(path);
	if (load_err != OK) {
		return AIToolResult::error("Failed to open '" + path + "': " + String(error_names[load_err]) + ".");
	}
	return AIToolResult::ok("Opened " + path + ". It is now the edited scene.");
}

static AIToolResult _scene_save(const Dictionary &p_args) {
	if (!AIEditorToolContext::has_editor()) {
		return AIToolResult::error("Saving scenes needs the editor.");
	}
	Node *root = AIEditorToolContext::get_scene_root();
	if (!root) {
		return AIToolResult::error("No scene is open in the editor.");
	}
	if (root->get_scene_file_path().is_empty()) {
		return AIToolResult::error("The edited scene has never been saved and has no path. Ask the user to save it, or create a new scene with scene_create.");
	}
	const Error err = EditorInterface::get_singleton()->save_scene();
	if (err != OK) {
		return AIToolResult::error("Failed to save the scene: " + String(error_names[err]) + ".");
	}
	return AIToolResult::ok("Saved " + root->get_scene_file_path() + ".");
}

// scene_create

static AIToolResult _scene_create(const Dictionary &p_args) {
	String path;
	const String err = AIEditorToolContext::validate_res_path(ai_arg_string(p_args, "path"), path);
	if (!err.is_empty()) {
		return AIToolResult::error(err);
	}
	if (!_is_scene_path(path)) {
		return AIToolResult::error("Scene paths must end with .tscn or .scn.");
	}
	if (FileAccess::exists(path) && !ai_arg_bool(p_args, "overwrite", false)) {
		return AIToolResult::error("'" + path + "' already exists. Pass overwrite: true to replace it.");
	}
	const String type = ai_arg_string(p_args, "root_type");
	if (!ClassDB::class_exists(type) || !ClassDB::is_parent_class(type, "Node")) {
		return AIToolResult::error("'" + type + "' is not a Node class.");
	}
	if (!ClassDB::can_instantiate(type)) {
		return AIToolResult::error("'" + type + "' cannot be instantiated.");
	}
	String name = ai_arg_string(p_args, "root_name", path.get_file().get_basename().to_pascal_case()).validate_node_name();
	if (name.is_empty()) {
		name = type;
	}
	Node *node = Object::cast_to<Node>(ClassDB::instantiate(type));
	ERR_FAIL_NULL_V(node, AIToolResult::error("Failed to create " + type + "."));
	node->set_name(name);
	Ref<PackedScene> scene;
	scene.instantiate();
	const Error pack_err = scene->pack(node);
	memdelete(node);
	if (pack_err != OK) {
		return AIToolResult::error("Failed to pack the scene: " + String(error_names[pack_err]) + ".");
	}
	DirAccess::make_dir_recursive_absolute(ProjectSettings::get_singleton()->globalize_path(path.get_base_dir()));
	const Error save_err = ResourceSaver::save(scene, path);
	if (save_err != OK) {
		return AIToolResult::error("Failed to save '" + path + "': " + String(error_names[save_err]) + ".");
	}
	AIEditorToolContext::notify_file_changed(path);
	String text = vformat("Created %s with root %s (%s).", path, name, type);
	if (ai_arg_bool(p_args, "open", false) && AIEditorToolContext::has_editor()) {
		const Error open_err = EditorNode::get_singleton()->load_scene(path);
		text += open_err == OK ? String(" Opened it in the editor.") : String(" Could not open it: ") + error_names[open_err] + ".";
	}
	Dictionary d;
	d["path"] = path;
	d["root_name"] = name;
	d["root_type"] = type;
	return AIToolResult::ok(text, d);
}

void ai_append_scene_tools(Vector<Ref<AITool>> &r_tools) {
	r_tools.push_back(AIFunctionTool::create("editor_get_state",
			"Returns the editor state: project name and path, Godot version, open scenes, the edited scene, the selected nodes and whether the game is running. Call it first to get your bearings.",
			AITool::make_schema(Dictionary()), AIRisk::READ, &_editor_get_state));
	{
		Dictionary props;
		props["scene_path"] = ai_prop("string", "Optional res:// path of a .tscn/.scn to inspect without opening it. Default: the edited scene.");
		props["root"] = ai_prop("string", "Optional node path to start from, relative to the scene root. Default '.' (the root).");
		props["max_depth"] = ai_prop("integer", "Maximum depth below the start node (default 8).");
		r_tools.push_back(AIFunctionTool::create("scene_get_tree",
				"Lists the node tree of the edited scene (or of a scene file): name, type, path, script, instanced scene and child count of each node. Node paths are relative to the scene root.",
				AITool::make_schema(props), AIRisk::READ, &_scene_get_tree));
	}
	{
		Dictionary props;
		props["path"] = ai_prop("string", "res:// path of the scene to open.");
		r_tools.push_back(AIFunctionTool::create("scene_open",
				"Opens a scene in the editor (or switches to its tab) and makes it the edited scene.",
				AITool::make_schema(props, { "path" }), AIRisk::EDIT_UNDOABLE, &_scene_open));
	}
	r_tools.push_back(AIFunctionTool::create("scene_save",
			"Saves the edited scene to its file.",
			AITool::make_schema(Dictionary()), AIRisk::WRITE_FS, &_scene_save));
	{
		Dictionary props;
		props["path"] = ai_prop("string", "res:// path of the new scene, ending with .tscn.");
		props["root_type"] = ai_prop("string", "Class of the root node, e.g. Node2D, Node3D, Control, CharacterBody3D.");
		props["root_name"] = ai_prop("string", "Name of the root node. Default: the file name in PascalCase.");
		props["open"] = ai_prop("boolean", "Open the new scene in the editor (default false).");
		props["overwrite"] = ai_prop("boolean", "Replace an existing file (default false).");
		r_tools.push_back(AIFunctionTool::create("scene_create",
				"Creates a new scene file with a single root node.",
				AITool::make_schema(props, { "path", "root_type" }), AIRisk::WRITE_FS, &_scene_create));
	}
}
