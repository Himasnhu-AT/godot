/**************************************************************************/
/*  node_tools.cpp                                                        */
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

#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/templates/pair.h"
#include "scene/main/node.h"
#include "scene/resources/packed_scene.h"

static constexpr int MAX_REPORTED_PROPERTIES = 200;

static bool _is_reportable(const PropertyInfo &p_info) {
	if (p_info.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP | PROPERTY_USAGE_INTERNAL)) {
		return false;
	}
	return (p_info.usage & PROPERTY_USAGE_EDITOR) || (p_info.usage & PROPERTY_USAGE_STORAGE);
}

static String _type_label(const PropertyInfo &p_info) {
	if (p_info.type == Variant::OBJECT && !p_info.hint_string.is_empty()) {
		return p_info.hint_string;
	}
	if (p_info.type == Variant::INT && p_info.hint == PROPERTY_HINT_ENUM) {
		return "enum(" + p_info.hint_string + ")";
	}
	return p_info.type == Variant::NIL ? String("Variant") : Variant::get_type_name(p_info.type);
}

// Converts every value in p_properties for p_node. On failure returns a message and converts nothing.
static String _convert_properties(Node *p_node, const Dictionary &p_properties, Vector<Pair<StringName, Variant>> &r_values) {
	Vector<String> errors;
	for (const KeyValue<Variant, Variant> &E : p_properties) {
		const StringName name = String(E.key);
		if (name == SNAME("name")) {
			errors.push_back("'name': use node_rename to rename nodes");
			continue;
		}
		Variant value;
		const String err = ai_json_to_property(p_node, name, E.value, value);
		if (!err.is_empty()) {
			errors.push_back("'" + String(name) + "': " + err);
			continue;
		}
		r_values.push_back(Pair<StringName, Variant>(name, value));
	}
	return errors.is_empty() ? String() : "Invalid properties: " + String("; ").join(errors) + ". Nothing was changed.";
}

static String _validate_node_type(const String &p_type) {
	if (!ClassDB::class_exists(p_type)) {
		return "Unknown class '" + p_type + "'.";
	}
	if (!ClassDB::is_parent_class(p_type, "Node")) {
		return "'" + p_type + "' is not a Node class.";
	}
	if (!ClassDB::can_instantiate(p_type)) {
		return "'" + p_type + "' cannot be instantiated (abstract or editor-only).";
	}
	return String();
}

static Node *_find_scene_node(const Dictionary &p_args, const String &p_key, AIToolResult &r_error) {
	String err;
	Node *node = AIEditorToolContext::find_node(ai_arg_string(p_args, p_key), &err);
	if (!node) {
		r_error = AIToolResult::error(err);
	}
	return node;
}

// Like _find_scene_node, but also refuses nodes whose changes the scene could not save (see check_node_editable).
static Node *_find_editable_node(const Dictionary &p_args, const String &p_key, bool p_structural, AIToolResult &r_error) {
	Node *node = _find_scene_node(p_args, p_key, r_error);
	if (!node) {
		return nullptr;
	}
	const String err = AIEditorToolContext::check_node_editable(node, p_structural);
	if (!err.is_empty()) {
		r_error = AIToolResult::error(err);
		return nullptr;
	}
	return node;
}

// node_get_properties

static AIToolResult _node_get_properties(const Dictionary &p_args) {
	AIToolResult error;
	Node *node = _find_scene_node(p_args, "node_path", error);
	if (!node) {
		return error;
	}
	const Vector<String> wanted = ai_arg_string_list(p_args, "properties");
	Dictionary values;
	Dictionary types;
	Array missing;
	int count = 0;
	bool truncated = false;
	if (wanted.is_empty()) {
		List<PropertyInfo> props;
		node->get_property_list(&props);
		for (const PropertyInfo &pi : props) {
			if (!_is_reportable(pi) || values.has(pi.name)) {
				continue;
			}
			if (count++ >= MAX_REPORTED_PROPERTIES) {
				truncated = true;
				break;
			}
			values[pi.name] = ai_variant_to_json(node->get(pi.name));
			types[pi.name] = _type_label(pi);
		}
	} else {
		for (const String &name : wanted) {
			PropertyInfo pi;
			if (!ai_get_property_info(node, name, pi)) {
				missing.push_back(name);
				continue;
			}
			values[name] = ai_variant_to_json(node->get(name));
			types[name] = _type_label(pi);
		}
	}
	Dictionary d;
	d["node_path"] = AIEditorToolContext::get_node_path(node);
	d["type"] = node->get_class();
	d["properties"] = values;
	d["types"] = types;
	if (!missing.is_empty()) {
		d["missing"] = missing;
	}
	if (truncated) {
		d["truncated"] = true;
	}
	return ai_ok_with_json(vformat("%d properties of %s (%s)%s.", values.size(), d["node_path"], node->get_class(), truncated ? ", truncated: ask for specific names" : ""), d);
}

// node_add / node_instantiate_scene

static AIToolResult _add_node_undoable(Node *p_parent, Node *p_node, const Dictionary &p_properties, const String &p_action) {
	Vector<Pair<StringName, Variant>> values;
	const String err = _convert_properties(p_node, p_properties, values);
	if (!err.is_empty()) {
		memdelete(p_node);
		return AIToolResult::error(err);
	}
	for (const Pair<StringName, Variant> &E : values) {
		p_node->set(E.first, E.second);
	}
	Node *root = AIEditorToolContext::get_scene_root();
	AIEditorToolContext::create_action(p_action);
	AIEditorToolContext::add_do_method(p_parent, "add_child", p_node, true);
	AIEditorToolContext::add_do_method(p_node, "set_owner", root);
	AIEditorToolContext::add_do_reference(p_node);
	AIEditorToolContext::add_undo_method(p_parent, "remove_child", p_node);
	AIEditorToolContext::commit_action();

	Dictionary d;
	d["node_path"] = AIEditorToolContext::get_node_path(p_node);
	d["name"] = p_node->get_name();
	d["type"] = p_node->get_class();
	return ai_ok_with_json(vformat("Added %s (%s). Undo with Ctrl+Z.", d["node_path"], p_node->get_class()), d);
}

static AIToolResult _node_add(const Dictionary &p_args) {
	AIToolResult error;
	Node *parent = _find_editable_node(p_args, "parent", false, error);
	if (!parent) {
		return error;
	}
	const String type = ai_arg_string(p_args, "type");
	const String type_err = _validate_node_type(type);
	if (!type_err.is_empty()) {
		return AIToolResult::error(type_err);
	}
	const String name = ai_arg_string(p_args, "name", type).validate_node_name();
	if (name.is_empty()) {
		return AIToolResult::error("Invalid node name.");
	}
	Node *node = Object::cast_to<Node>(ClassDB::instantiate(type));
	ERR_FAIL_NULL_V(node, AIToolResult::error("Failed to create " + type + "."));
	node->set_name(name);
	return _add_node_undoable(parent, node, p_args.get("properties", Dictionary()), "Add " + type + " '" + name + "'");
}

static AIToolResult _node_instantiate_scene(const Dictionary &p_args) {
	AIToolResult error;
	Node *parent = _find_editable_node(p_args, "parent", false, error);
	if (!parent) {
		return error;
	}
	String path;
	const String path_err = AIEditorToolContext::validate_res_path(ai_arg_string(p_args, "scene_path"), path);
	if (!path_err.is_empty()) {
		return AIToolResult::error(path_err);
	}
	Node *root = AIEditorToolContext::get_scene_root();
	if (root->get_scene_file_path() == path) {
		return AIToolResult::error("A scene cannot be instanced inside itself.");
	}
	if (!ResourceLoader::exists(path)) {
		return AIToolResult::error("Scene not found: '" + path + "'.");
	}
	Ref<PackedScene> scene = ResourceLoader::load(path, "PackedScene");
	if (scene.is_null()) {
		return AIToolResult::error("'" + path + "' is not a scene.");
	}
	Node *node = scene->instantiate(PackedScene::GEN_EDIT_STATE_INSTANCE);
	if (!node) {
		return AIToolResult::error("Failed to instantiate '" + path + "'.");
	}
	node->set_scene_file_path(path);
	const String name = ai_arg_string(p_args, "name").validate_node_name();
	if (!name.is_empty()) {
		node->set_name(name);
	}
	return _add_node_undoable(parent, node, p_args.get("properties", Dictionary()), "Instantiate " + path.get_file());
}

// node_set_properties

static AIToolResult _node_set_properties(const Dictionary &p_args) {
	AIToolResult error;
	Node *node = _find_editable_node(p_args, "node_path", false, error);
	if (!node) {
		return error;
	}
	const Variant props = p_args.get("properties", Variant());
	if (props.get_type() != Variant::DICTIONARY || Dictionary(props).is_empty()) {
		return AIToolResult::error("'properties' must be a non-empty object of { name: value }.");
	}
	Vector<Pair<StringName, Variant>> values;
	const String err = _convert_properties(node, props, values);
	if (!err.is_empty()) {
		return AIToolResult::error(err);
	}
	AIEditorToolContext::create_action(vformat("Set %d properties on %s", values.size(), node->get_name()));
	for (const Pair<StringName, Variant> &E : values) {
		AIEditorToolContext::add_do_property(node, E.first, E.second);
		AIEditorToolContext::add_undo_property(node, E.first, node->get(E.first));
	}
	AIEditorToolContext::commit_action();

	Dictionary now;
	for (const Pair<StringName, Variant> &E : values) {
		now[E.first] = ai_variant_to_json(node->get(E.first));
	}
	Dictionary d;
	d["node_path"] = AIEditorToolContext::get_node_path(node);
	d["properties"] = now;
	return ai_ok_with_json(vformat("Set %d properties on %s.", values.size(), d["node_path"]), d);
}

// node_rename

static AIToolResult _node_rename(const Dictionary &p_args) {
	AIToolResult error;
	Node *node = _find_editable_node(p_args, "node_path", true, error);
	if (!node) {
		return error;
	}
	const String new_name = ai_arg_string(p_args, "new_name").validate_node_name();
	if (new_name.is_empty()) {
		return AIToolResult::error("Invalid new name.");
	}
	const String old_name = node->get_name();
	if (old_name == new_name) {
		return AIToolResult::ok("The node is already named '" + new_name + "'.");
	}
	AIEditorToolContext::create_action("Rename " + old_name + " to " + new_name);
	AIEditorToolContext::add_do_method(node, "set_name", new_name);
	AIEditorToolContext::add_undo_method(node, "set_name", old_name);
	AIEditorToolContext::commit_action();
	Dictionary d;
	d["node_path"] = AIEditorToolContext::get_node_path(node);
	d["name"] = node->get_name();
	return ai_ok_with_json("Renamed '" + old_name + "' to '" + String(node->get_name()) + "'.", d);
}

// node_reparent

static AIToolResult _node_reparent(const Dictionary &p_args) {
	AIToolResult error;
	Node *node = _find_editable_node(p_args, "node_path", true, error);
	if (!node) {
		return error;
	}
	Node *new_parent = _find_editable_node(p_args, "new_parent", false, error);
	if (!new_parent) {
		return error;
	}
	if (node == AIEditorToolContext::get_scene_root()) {
		return AIToolResult::error("The scene root cannot be reparented.");
	}
	if (node == new_parent || node->is_ancestor_of(new_parent)) {
		return AIToolResult::error("A node cannot become a child of itself or of its own descendant.");
	}
	Node *old_parent = node->get_parent();
	const int old_index = node->get_index();
	const int64_t index = ai_arg_int(p_args, "index", -1);

	AIEditorToolContext::create_action("Reparent " + String(node->get_name()));
	if (old_parent != new_parent) {
		AIEditorToolContext::add_do_method(node, "reparent", new_parent, true);
	}
	if (index >= 0) {
		AIEditorToolContext::add_do_method(new_parent, "move_child", node, index);
	}
	if (old_parent != new_parent) {
		AIEditorToolContext::add_undo_method(node, "reparent", old_parent, true);
	}
	AIEditorToolContext::add_undo_method(old_parent, "move_child", node, old_index);
	AIEditorToolContext::commit_action();

	Dictionary d;
	d["node_path"] = AIEditorToolContext::get_node_path(node);
	d["index"] = node->get_index();
	return ai_ok_with_json("Moved node to " + String(d["node_path"]) + ".", d);
}

// node_connect_signal

static AIToolResult _node_connect_signal(const Dictionary &p_args) {
	AIToolResult error;
	Node *from = _find_editable_node(p_args, "from", false, error);
	if (!from) {
		return error;
	}
	Node *to = _find_editable_node(p_args, "to", false, error);
	if (!to) {
		return error;
	}
	const StringName signal = ai_arg_string(p_args, "signal");
	const StringName method = ai_arg_string(p_args, "method");
	if (String(method).is_empty() || !String(method).is_valid_ascii_identifier()) {
		return AIToolResult::error("'method' must be a valid method name.");
	}
	if (!from->has_signal(signal)) {
		List<MethodInfo> signals;
		from->get_signal_list(&signals);
		Vector<String> names;
		for (const MethodInfo &mi : signals) {
			names.push_back(mi.name);
		}
		return AIToolResult::error(vformat("%s has no signal '%s'. Available: %s.", from->get_class(), signal, String(", ").join(names)));
	}
	const Callable callable(to, method);
	if (from->is_connected(signal, callable)) {
		return AIToolResult::error("This signal is already connected to that method.");
	}
	const int flags = int(ai_arg_int(p_args, "flags", 0)) | Object::CONNECT_PERSIST;
	AIEditorToolContext::create_action(vformat("Connect %s.%s to %s.%s", from->get_name(), signal, to->get_name(), method));
	AIEditorToolContext::add_do_method(from, "connect", signal, callable, flags);
	AIEditorToolContext::add_undo_method(from, "disconnect", signal, callable);
	AIEditorToolContext::commit_action();
	String text = vformat("Connected %s.%s to %s.%s().", AIEditorToolContext::get_node_path(from), signal, AIEditorToolContext::get_node_path(to), method);
	if (!to->has_method(method)) {
		text += " Note: the target has no method '" + String(method) + "' yet; add it to its script.";
	}
	return AIToolResult::ok(text);
}

// node_delete

struct DeletedNode {
	Node *node = nullptr;
	Node *parent = nullptr;
	int index = 0;
};

struct DeletedNodeIndexOrder {
	bool operator()(const DeletedNode &p_a, const DeletedNode &p_b) const {
		return p_a.index < p_b.index;
	}
};

static void _collect_owned(Node *p_node, Vector<Pair<Node *, Node *>> &r_owners) {
	for (int i = 0; i < p_node->get_child_count(); i++) {
		Node *child = p_node->get_child(i);
		if (child->get_owner()) {
			r_owners.push_back(Pair<Node *, Node *>(child, child->get_owner()));
		}
		_collect_owned(child, r_owners);
	}
}

static AIToolResult _node_delete(const Dictionary &p_args) {
	const Vector<String> paths = ai_arg_string_list(p_args, "node_paths");
	if (paths.is_empty()) {
		return AIToolResult::error("'node_paths' must list at least one node.");
	}
	Node *root = AIEditorToolContext::get_scene_root();
	Vector<Node *> nodes;
	for (const String &path : paths) {
		String err;
		Node *node = AIEditorToolContext::find_node(path, &err);
		if (!node) {
			return AIToolResult::error(err + " Nothing was deleted.");
		}
		if (node == root) {
			return AIToolResult::error("The scene root cannot be deleted. Nothing was deleted.");
		}
		const String editable_err = AIEditorToolContext::check_node_editable(node, true);
		if (!editable_err.is_empty()) {
			return AIToolResult::error(editable_err + " Nothing was deleted.");
		}
		if (!nodes.has(node)) {
			nodes.push_back(node);
		}
	}
	// Drop nodes whose ancestor is deleted too, then restore siblings in index order on undo.
	Vector<DeletedNode> deleted;
	for (Node *node : nodes) {
		bool covered = false;
		for (Node *other : nodes) {
			covered = covered || (other != node && other->is_ancestor_of(node));
		}
		if (!covered) {
			DeletedNode dn;
			dn.node = node;
			dn.parent = node->get_parent();
			dn.index = node->get_index();
			deleted.push_back(dn);
		}
	}
	deleted.sort_custom<DeletedNodeIndexOrder>();

	Array removed;
	AIEditorToolContext::create_action(deleted.size() == 1 ? "Delete " + String(deleted[0].node->get_name()) : vformat("Delete %d nodes", deleted.size()));
	for (const DeletedNode &dn : deleted) {
		removed.push_back(AIEditorToolContext::get_node_path(dn.node));
		AIEditorToolContext::add_do_method(dn.parent, "remove_child", dn.node);
		AIEditorToolContext::add_undo_method(dn.parent, "add_child", dn.node, true);
		AIEditorToolContext::add_undo_method(dn.parent, "move_child", dn.node, dn.index);
		AIEditorToolContext::add_undo_method(dn.node, "set_owner", dn.node->get_owner());
		Vector<Pair<Node *, Node *>> owners;
		_collect_owned(dn.node, owners);
		for (const Pair<Node *, Node *> &E : owners) {
			AIEditorToolContext::add_undo_method(E.first, "set_owner", E.second);
		}
		AIEditorToolContext::add_undo_reference(dn.node);
	}
	AIEditorToolContext::commit_action();
	Dictionary d;
	d["deleted"] = removed;
	return ai_ok_with_json(vformat("Deleted %d node(s). Undo with Ctrl+Z.", removed.size()), d);
}

// node_attach_script

static AIToolResult _node_attach_script(const Dictionary &p_args) {
	AIToolResult error;
	Node *node = _find_editable_node(p_args, "node_path", false, error);
	if (!node) {
		return error;
	}
	String path;
	const String path_err = AIEditorToolContext::validate_res_path(ai_arg_string(p_args, "script_path"), path);
	if (!path_err.is_empty()) {
		return AIToolResult::error(path_err);
	}
	if (!ResourceLoader::exists(path)) {
		return AIToolResult::error("Script not found: '" + path + "'. Create it with script_create first.");
	}
	Ref<Script> script = ResourceLoader::load(path);
	if (script.is_null()) {
		return AIToolResult::error("'" + path + "' is not a script.");
	}
	// Empty when the script does not compile; the editor attaches such scripts too.
	const StringName base = script->get_instance_base_type();
	if (base != StringName() && !ClassDB::is_parent_class(node->get_class_name(), base)) {
		return AIToolResult::error(vformat("'%s' extends %s, which %s (%s) is not. Use a script that extends %s or one of its parents.", path, base, AIEditorToolContext::get_node_path(node), node->get_class(), node->get_class()));
	}
	const Variant old_script = node->get_script();
	AIEditorToolContext::create_action("Attach " + path.get_file() + " to " + String(node->get_name()));
	AIEditorToolContext::add_do_method(node, "set_script", script);
	AIEditorToolContext::add_undo_method(node, "set_script", old_script);
	AIEditorToolContext::commit_action();
	Dictionary d;
	d["node_path"] = AIEditorToolContext::get_node_path(node);
	d["script_path"] = path;
	return ai_ok_with_json(vformat("Attached %s to %s. Undo with Ctrl+Z.", path, d["node_path"]), d);
}

// editor_select

static AIToolResult _editor_select(const Dictionary &p_args) {
	Vector<Node *> nodes;
	for (const String &path : ai_arg_string_list(p_args, "node_paths")) {
		String err;
		Node *node = AIEditorToolContext::find_node(path, &err);
		if (!node) {
			return AIToolResult::error(err);
		}
		nodes.push_back(node);
	}
	AIEditorToolContext::set_selection(nodes);
	return AIToolResult::ok(nodes.is_empty() ? String("Cleared the selection.") : vformat("Selected %d node(s).", nodes.size()));
}

void ai_append_node_tools(Vector<Ref<AITool>> &r_tools) {
	const String path_note = " Node paths are relative to the edited scene root ('.' is the root) or absolute as in the game ('/root/<root name>/...').";
	{
		Dictionary props;
		props["node_path"] = ai_prop("string", "Path of the node.");
		props["properties"] = ai_array_prop("string", "Optional property names to read. Default: every editor-visible property.");
		r_tools.push_back(AIFunctionTool::create("node_get_properties",
				"Reads property values of a node in the edited scene as JSON, with their types." + path_note,
				AITool::make_schema(props, { "node_path" }), AIRisk::READ, &_node_get_properties));
	}
	const String value_note = " Values are JSON: vectors as [x, y, z] or {x, y, z}, colors as \"#rrggbb\", resources as \"res://...\" or {\"type\": \"BoxMesh\", ...properties}, enums as integers or names. Scripts can't be set here: use node_attach_script.";
	{
		Dictionary props;
		props["parent"] = ai_prop("string", "Path of the parent node.");
		props["type"] = ai_prop("string", "Node class, e.g. Sprite2D, MeshInstance3D, Button.");
		props["name"] = ai_prop("string", "Name of the new node.");
		props["properties"] = ai_object_prop("Optional initial property values." + value_note);
		r_tools.push_back(AIFunctionTool::create("node_add",
				"Adds a new node to the edited scene (undoable)." + path_note,
				AITool::make_schema(props, { "parent", "type", "name" }), AIRisk::EDIT_UNDOABLE, &_node_add));
	}
	{
		Dictionary props;
		props["parent"] = ai_prop("string", "Path of the parent node.");
		props["scene_path"] = ai_prop("string", "res:// path of the scene to instance.");
		props["name"] = ai_prop("string", "Optional name of the instance.");
		props["properties"] = ai_object_prop("Optional property values for the instance root." + value_note);
		r_tools.push_back(AIFunctionTool::create("node_instantiate_scene",
				"Instances a scene file as a child node in the edited scene (undoable)." + path_note,
				AITool::make_schema(props, { "parent", "scene_path" }), AIRisk::EDIT_UNDOABLE, &_node_instantiate_scene));
	}
	{
		Dictionary props;
		props["node_path"] = ai_prop("string", "Path of the node.");
		props["properties"] = ai_object_prop("Property values by name." + value_note);
		r_tools.push_back(AIFunctionTool::create("node_set_properties",
				"Sets several properties of a node in one undoable action. Fails without changing anything if a value is invalid." + path_note,
				AITool::make_schema(props, { "node_path", "properties" }), AIRisk::EDIT_UNDOABLE, &_node_set_properties));
	}
	{
		Dictionary props;
		props["node_path"] = ai_prop("string", "Path of the node.");
		props["new_name"] = ai_prop("string", "New name.");
		r_tools.push_back(AIFunctionTool::create("node_rename", "Renames a node (undoable)." + path_note,
				AITool::make_schema(props, { "node_path", "new_name" }), AIRisk::EDIT_UNDOABLE, &_node_rename));
	}
	{
		Dictionary props;
		props["node_path"] = ai_prop("string", "Path of the node to move.");
		props["new_parent"] = ai_prop("string", "Path of the new parent.");
		props["index"] = ai_prop("integer", "Optional position among the new parent's children.");
		r_tools.push_back(AIFunctionTool::create("node_reparent",
				"Moves a node under another parent, keeping its global transform (undoable)." + path_note,
				AITool::make_schema(props, { "node_path", "new_parent" }), AIRisk::EDIT_UNDOABLE, &_node_reparent));
	}
	{
		Dictionary props;
		props["from"] = ai_prop("string", "Path of the node that emits the signal.");
		props["signal"] = ai_prop("string", "Signal name, e.g. pressed, body_entered.");
		props["to"] = ai_prop("string", "Path of the node whose script receives the signal.");
		props["method"] = ai_prop("string", "Method to call on the target, e.g. _on_button_pressed.");
		props["flags"] = ai_prop("integer", "Optional Object.ConnectFlags (CONNECT_PERSIST is always added).");
		r_tools.push_back(AIFunctionTool::create("node_connect_signal",
				"Connects a signal between two nodes of the edited scene; the connection is saved with the scene (undoable)." + path_note,
				AITool::make_schema(props, { "from", "signal", "to", "method" }), AIRisk::EDIT_UNDOABLE, &_node_connect_signal));
	}
	{
		Dictionary props;
		props["node_path"] = ai_prop("string", "Path of the node.");
		props["script_path"] = ai_prop("string", "res:// path of an existing script, e.g. one made with script_create.");
		r_tools.push_back(AIFunctionTool::create("node_attach_script",
				"Attaches a script file to a node, replacing its current script (undoable). The script's code will run in the game, and in the editor for @tool scripts, so this asks for approval." + path_note,
				AITool::make_schema(props, { "node_path", "script_path" }), AIRisk::EXECUTE, &_node_attach_script));
	}
	{
		Dictionary props;
		props["node_paths"] = ai_array_prop("string", "Paths of the nodes to select. Empty clears the selection.");
		r_tools.push_back(AIFunctionTool::create("editor_select", "Selects nodes in the editor (scene dock and inspector)." + path_note,
				AITool::make_schema(props, { "node_paths" }), AIRisk::EDIT_UNDOABLE, &_editor_select));
	}
	{
		Dictionary props;
		props["node_paths"] = ai_array_prop("string", "Paths of the nodes to delete, with their children.");
		r_tools.push_back(AIFunctionTool::create("node_delete",
				"Deletes nodes and their children from the edited scene (undoable)." + path_note,
				AITool::make_schema(props, { "node_paths" }), AIRisk::DESTRUCTIVE, &_node_delete));
	}
}
