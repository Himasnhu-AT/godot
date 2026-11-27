/**************************************************************************/
/*  test_ai_editor_tools.h                                                */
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

#include "../core/ai_ops_executor.h"
#include "../core/ai_tool_registry.h"
#include "../editor/ai_debug_bridge.h"
#include "../editor/tools/ai_editor_tools.h"
#include "../editor/tools/ai_tool_context.h"
#include "support/temp_project_dir.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/script_language.h"
#include "core/object/undo_redo.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/material.h"
#include "tests/test_macros.h"

namespace TestAIEditorTools {

class ToolProbe : public Object {
public:
	int done_calls = 0;
	Dictionary last_result;
	int approval_calls = 0;
	uint64_t last_approval_id = 0;

	void on_done(uint64_t p_id, const Dictionary &p_result) {
		done_calls++;
		last_result = p_result;
	}
	void on_approval(uint64_t p_id, const Dictionary &p_info) {
		approval_calls++;
		last_approval_id = p_id;
	}
};

// A scene root in the SceneTree, a standalone UndoRedo and every editor tool registered, as the editor would.
struct EditorToolsFixture {
	Node3D *root = nullptr;
	UndoRedo *undo_redo = nullptr;
	ToolProbe probe;
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();

	Node *holder = nullptr;

	// p_nested puts the scene root below another node, as in the editor ("/root/EditorNode/.../Main").
	explicit EditorToolsFixture(bool p_nested = false) {
		root = memnew(Node3D);
		root->set_name("Main");
		if (p_nested) {
			holder = memnew(Node);
			holder->set_name("EditorShell");
			SceneTree::get_singleton()->get_root()->add_child(holder);
			holder->add_child(root);
		} else {
			SceneTree::get_singleton()->get_root()->add_child(root);
		}
		undo_redo = memnew(UndoRedo);
		AIEditorToolContext::set_test_overrides(root, undo_redo);
		ai_register_editor_tools();
		executor->set_approval_mode(AIApprovalMode::AUTO_UNDOABLE);
		executor->connect(SNAME("approval_requested"), callable_mp(&probe, &ToolProbe::on_approval));
	}

	~EditorToolsFixture() {
		executor->disconnect(SNAME("approval_requested"), callable_mp(&probe, &ToolProbe::on_approval));
		executor->poll(1000000);
		ai_unregister_editor_tools();
		AIEditorToolContext::set_test_overrides(nullptr, nullptr);
		undo_redo->clear_history(); // Frees nodes kept alive by undo references.
		memdelete(undo_redo);
		root->get_parent()->remove_child(root);
		memdelete(root);
		if (holder) {
			SceneTree::get_singleton()->get_root()->remove_child(holder);
			memdelete(holder);
		}
	}

	// Adds a node owned by the scene root, as if it had been loaded with the scene.
	template <typename T>
	T *add_owned(Node *p_parent, const String &p_name) {
		T *node = memnew(T);
		node->set_name(p_name);
		p_parent->add_child(node);
		node->set_owner(root);
		return node;
	}

	// Adds an instance of p_scene_path (not editable) with one child "Mesh" owned by the instance root.
	Node3D *add_instance(Node *p_parent, const String &p_name, const String &p_scene_path) {
		Node3D *instance = add_owned<Node3D>(p_parent, p_name);
		instance->set_scene_file_path(p_scene_path);
		Node3D *mesh = memnew(Node3D);
		mesh->set_name("Mesh");
		instance->add_child(mesh);
		mesh->set_owner(instance);
		return instance;
	}

	// Submits a tool that asks for approval, approves it and returns the result.
	Dictionary run_approved(const String &p_tool, const Dictionary &p_args) {
		probe.done_calls = 0;
		probe.last_result = Dictionary();
		const int approvals_before = probe.approval_calls;
		executor->submit(p_tool, p_args, "test", callable_mp(&probe, &ToolProbe::on_done));
		executor->poll(1000000);
		if (probe.approval_calls > approvals_before) {
			executor->resolve_approval(probe.last_approval_id, true);
			executor->poll(1000000);
		}
		return probe.last_result;
	}

	Dictionary run(const String &p_tool, const Dictionary &p_args) {
		probe.done_calls = 0;
		probe.last_result = Dictionary();
		executor->submit(p_tool, p_args, "test", callable_mp(&probe, &ToolProbe::on_done));
		executor->poll(1000000);
		return probe.last_result;
	}
};

static bool _is_error(const Dictionary &p_result) {
	return p_result.is_empty() || bool(p_result["is_error"]);
}

TEST_CASE("[AI][EditorTools][SceneTree] Every editor tool is registered with an object schema") {
	// Arrange
	EditorToolsFixture f;
	const char *expected[] = { "editor_get_state", "scene_get_tree", "node_get_properties", "class_docs", "fs_list", "fs_read_file",
		"editor_get_errors", "editor_screenshot", "script_validate", "node_add", "node_instantiate_scene", "node_set_properties",
		"node_rename", "node_reparent", "node_connect_signal", "editor_select", "scene_open", "scene_save", "node_delete",
		"scene_create", "fs_write_file", "script_create", "project_set_setting", "game_run", "game_stop", "node_attach_script" };

	// Act
	AIToolRegistry *registry = AIToolRegistry::get_singleton();

	// Assert
	for (const char *name : expected) {
		INFO(name);
		Ref<AITool> tool = registry->get_tool(name);
		REQUIRE(tool.is_valid());
		CHECK(String(tool->get_input_schema()["type"]) == "object");
		CHECK_FALSE(tool->get_description().is_empty());
	}
	CHECK(registry->get_tool("node_delete")->get_risk() == AIRisk::DESTRUCTIVE);
	CHECK(registry->get_tool("fs_write_file")->get_risk() == AIRisk::WRITE_FS);
	CHECK(registry->get_tool("game_run")->get_risk() == AIRisk::EXECUTE);
	CHECK(registry->get_tool("node_attach_script")->get_risk() == AIRisk::EXECUTE);
}

TEST_CASE("[AI][EditorTools][SceneTree] node_add then undo restores the tree") {
	// Arrange
	EditorToolsFixture f;
	Dictionary args;
	args["parent"] = ".";
	args["type"] = "MeshInstance3D";
	args["name"] = "Box";

	// Act
	const Dictionary result = f.run("node_add", args);
	Node *added = f.root->get_node_or_null(NodePath("Box"));
	const bool owned_by_scene = added && added->get_owner() == f.root;
	f.undo_redo->undo();
	const bool gone_after_undo = f.root->get_node_or_null(NodePath("Box")) == nullptr;
	f.undo_redo->redo();

	// Assert
	CHECK_FALSE(_is_error(result));
	CHECK(added != nullptr);
	CHECK(owned_by_scene);
	CHECK(gone_after_undo);
	CHECK(f.root->get_node_or_null(NodePath("Box")) == added);
	CHECK(f.undo_redo->get_current_action_name() == "AI: Add MeshInstance3D 'Box'");
}

TEST_CASE("[AI][EditorTools][SceneTree] node_add rejects classes that are not nodes") {
	// Arrange
	EditorToolsFixture f;
	Dictionary args;
	args["parent"] = ".";
	args["type"] = "BoxMesh";
	args["name"] = "NotANode";

	// Act
	const Dictionary result = f.run("node_add", args);

	// Assert
	CHECK(_is_error(result));
	CHECK(f.root->get_child_count() == 0);
}

TEST_CASE("[AI][EditorTools][SceneTree] node_set_properties converts Vector3, Resource and Color in one undoable action") {
	// Arrange
	EditorToolsFixture f;
	MeshInstance3D *box = f.add_owned<MeshInstance3D>(f.root, "Box");
	Dictionary material;
	material["type"] = "StandardMaterial3D";
	material["albedo_color"] = "#ff0000";
	Dictionary mesh;
	mesh["type"] = "BoxMesh";
	mesh["size"] = Array({ 2, 2, 2 });
	Dictionary props;
	props["position"] = Array({ 1, 2, 3 });
	props["mesh"] = mesh;
	props["material_override"] = material;
	Dictionary args;
	args["node_path"] = "Box";
	args["properties"] = props;

	// Act
	const Dictionary result = f.run("node_set_properties", args);
	const Vector3 position = box->get_position();
	Ref<BoxMesh> box_mesh = box->get_mesh();
	Ref<StandardMaterial3D> mat = box->get_material_override();
	f.undo_redo->undo();

	// Assert
	CHECK_FALSE(_is_error(result));
	CHECK(position == Vector3(1, 2, 3));
	REQUIRE(box_mesh.is_valid());
	CHECK(box_mesh->get_size() == Vector3(2, 2, 2));
	REQUIRE(mat.is_valid());
	CHECK(mat->get_albedo().is_equal_approx(Color(1, 0, 0)));
	CHECK(box->get_position() == Vector3());
	CHECK(box->get_mesh().is_null());
	CHECK(box->get_material_override().is_null());
}

TEST_CASE("[AI][EditorTools][SceneTree] node_set_properties with one invalid value changes nothing") {
	// Arrange
	EditorToolsFixture f;
	MeshInstance3D *box = f.add_owned<MeshInstance3D>(f.root, "Box");
	Dictionary props;
	props["position"] = Array({ 1, 2, 3 });
	props["visible"] = Array({ 1 });
	Dictionary args;
	args["node_path"] = "Box";
	args["properties"] = props;

	// Act
	const Dictionary result = f.run("node_set_properties", args);

	// Assert
	CHECK(_is_error(result));
	CHECK(String(result["text"]).contains("visible"));
	CHECK(box->get_position() == Vector3());
	CHECK_FALSE(f.undo_redo->has_undo());
}

TEST_CASE("[AI][EditorTools][SceneTree] res:// paths that escape the project or touch .godot are rejected") {
	// Arrange
	EditorToolsFixture f;
	String normalized;
	Dictionary read_args;
	read_args["path"] = "res://../outside.txt";

	// Act
	const String escape = AIEditorToolContext::validate_res_path("res://a/../../etc/passwd", normalized);
	const String godot_dir = AIEditorToolContext::validate_res_path("res://.godot/editor/x.cfg", normalized);
	const String other_scheme = AIEditorToolContext::validate_res_path("user://save.dat", normalized);
	const String absolute = AIEditorToolContext::validate_res_path("/etc/passwd", normalized);
	const String fine = AIEditorToolContext::validate_res_path("res://scripts/../player.gd", normalized);
	const Dictionary read_result = f.run("fs_read_file", read_args);

	// Assert
	CHECK_FALSE(escape.is_empty());
	CHECK_FALSE(godot_dir.is_empty());
	CHECK_FALSE(other_scheme.is_empty());
	CHECK_FALSE(absolute.is_empty());
	CHECK(fine.is_empty());
	CHECK(normalized == "res://player.gd");
	CHECK(_is_error(read_result));
}

TEST_CASE("[AI][EditorTools][SceneTree] Node paths cannot reach nodes outside the edited scene") {
	// Arrange
	EditorToolsFixture f;
	f.add_owned<Node3D>(f.root, "Child");
	String err;

	// Act
	Node *outside = AIEditorToolContext::find_node("..", &err);
	Node *child = AIEditorToolContext::find_node("Child");
	Node *child_with_root_name = AIEditorToolContext::find_node("Main/Child");
	Node *root = AIEditorToolContext::find_node(".");

	// Assert
	CHECK(outside == nullptr);
	CHECK_FALSE(err.is_empty());
	CHECK(child != nullptr);
	CHECK(child_with_root_name == child);
	CHECK(root == f.root);
}

TEST_CASE("[AI][EditorTools][SceneTree] node_delete asks for approval and undo restores node, index and owners") {
	// Arrange
	EditorToolsFixture f;
	f.add_owned<Node3D>(f.root, "First");
	Node3D *doomed = f.add_owned<Node3D>(f.root, "Doomed");
	Node3D *grandchild = f.add_owned<Node3D>(doomed, "Grandchild");
	f.add_owned<Node3D>(f.root, "Last");
	Dictionary args;
	args["node_paths"] = Array({ "Doomed" });

	// Act
	f.executor->submit("node_delete", args, "test", callable_mp(&f.probe, &ToolProbe::on_done));
	f.executor->poll(1000000);
	const int asked = f.probe.approval_calls;
	f.executor->resolve_approval(f.probe.last_approval_id, true);
	const bool removed = f.root->get_node_or_null(NodePath("Doomed")) == nullptr;
	f.undo_redo->undo();

	// Assert
	CHECK(asked == 1);
	CHECK_FALSE(_is_error(f.probe.last_result));
	CHECK(removed);
	CHECK(doomed->get_parent() == f.root);
	CHECK(doomed->get_index() == 1);
	CHECK(doomed->get_owner() == f.root);
	CHECK(grandchild->get_owner() == f.root);
}

TEST_CASE("[AI][EditorTools][SceneTree] node_rename and node_reparent are undoable") {
	// Arrange
	EditorToolsFixture f;
	Node3D *a = f.add_owned<Node3D>(f.root, "A");
	Node3D *b = f.add_owned<Node3D>(f.root, "B");
	Dictionary rename_args;
	rename_args["node_path"] = "A";
	rename_args["new_name"] = "Player";
	Dictionary reparent_args;
	reparent_args["node_path"] = "B";
	reparent_args["new_parent"] = "Player";

	// Act
	const Dictionary renamed = f.run("node_rename", rename_args);
	const Dictionary reparented = f.run("node_reparent", reparent_args);
	const bool moved = b->get_parent() == a && b->get_owner() == f.root;
	f.undo_redo->undo();
	const bool back = b->get_parent() == f.root && b->get_index() == 1;
	f.undo_redo->undo();

	// Assert
	CHECK_FALSE(_is_error(renamed));
	CHECK_FALSE(_is_error(reparented));
	CHECK(moved);
	CHECK(back);
	CHECK(String(a->get_name()) == "A");
}

TEST_CASE("[AI][EditorTools][SceneTree] node_reparent refuses to move a node under its own child") {
	// Arrange
	EditorToolsFixture f;
	Node3D *a = f.add_owned<Node3D>(f.root, "A");
	f.add_owned<Node3D>(a, "Inner");
	Dictionary args;
	args["node_path"] = "A";
	args["new_parent"] = "A/Inner";

	// Act
	const Dictionary result = f.run("node_reparent", args);

	// Assert
	CHECK(_is_error(result));
	CHECK(a->get_parent() == f.root);
}

TEST_CASE("[AI][EditorTools][SceneTree] node_connect_signal makes a persistent connection that undo removes") {
	// Arrange
	EditorToolsFixture f;
	Node3D *target = f.add_owned<Node3D>(f.root, "Target");
	Dictionary args;
	args["from"] = ".";
	args["signal"] = "renamed";
	args["to"] = "Target";
	args["method"] = "_on_main_renamed";
	const Callable callable(target, "_on_main_renamed");

	// Act
	const Dictionary result = f.run("node_connect_signal", args);
	const bool connected = f.root->is_connected("renamed", callable);
	List<Object::Connection> connections;
	f.root->get_signal_connection_list("renamed", &connections);
	bool persistent = false;
	for (const Object::Connection &c : connections) {
		persistent = persistent || (c.callable == callable && (c.flags & Object::CONNECT_PERSIST));
	}
	f.undo_redo->undo();

	// Assert
	CHECK_FALSE(_is_error(result));
	CHECK(connected);
	CHECK(persistent);
	CHECK_FALSE(f.root->is_connected("renamed", callable));
}

TEST_CASE("[AI][EditorTools][SceneTree] scene_get_tree and node_get_properties describe the edited scene") {
	// Arrange
	EditorToolsFixture f;
	Node3D *child = f.add_owned<Node3D>(f.root, "Child");
	f.add_owned<Node3D>(child, "Leaf");
	child->set_position(Vector3(1, 2, 3));
	Dictionary prop_args;
	prop_args["node_path"] = "Child";
	prop_args["properties"] = Array({ "position", "no_such_property" });

	// Act
	const Dictionary tree = f.run("scene_get_tree", Dictionary());
	const Dictionary props = f.run("node_get_properties", prop_args);

	// Assert
	CHECK_FALSE(_is_error(tree));
	const Array nodes = Dictionary(tree["structured"])["nodes"];
	REQUIRE(nodes.size() == 3);
	CHECK(String(Dictionary(nodes[2])["path"]) == "Child/Leaf");
	CHECK(String(tree["text"]).contains("Leaf (Node3D)"));
	CHECK_FALSE(_is_error(props));
	const Dictionary values = Dictionary(props["structured"])["properties"];
	CHECK(values["position"] == Variant(Array({ 1.0, 2.0, 3.0 })));
	CHECK(Array(Dictionary(props["structured"])["missing"]).size() == 1);
}

TEST_CASE("[AI][EditorTools][SceneTree] editor_get_errors returns errors captured after since_id") {
	// Arrange
	EditorToolsFixture f;
	REQUIRE(AIDebugBridge::get_singleton() != nullptr);
	const uint64_t since = AIDebugBridge::get_singleton()->get_last_id();
	Dictionary runtime_error;
	runtime_error["message"] = "Invalid call in game";
	runtime_error["file"] = "res://player.gd";
	runtime_error["line"] = 12;
	AIDebugBridge::get_singleton()->push_entry("runtime", runtime_error);
	ERR_PRINT_OFF;
	ERR_PRINT("AI bridge test error");
	ERR_PRINT_ON;
	Dictionary args;
	args["since_id"] = since;
	Dictionary runtime_args = args.duplicate();
	runtime_args["source"] = "runtime";

	// Act
	const Dictionary all = f.run("editor_get_errors", args);
	const Dictionary runtime_only = f.run("editor_get_errors", runtime_args);

	// Assert
	CHECK_FALSE(_is_error(all));
	CHECK(Array(Dictionary(all["structured"])["entries"]).size() == 2);
	CHECK(String(all["text"]).contains("AI bridge test error"));
	const Array runtime_entries = Dictionary(runtime_only["structured"])["entries"];
	REQUIRE(runtime_entries.size() == 1);
	CHECK(String(Dictionary(runtime_entries[0])["file"]) == "res://player.gd");
}

TEST_CASE("[AI][EditorTools][SceneTree] class_docs and script_validate answer without the editor") {
	// Arrange
	EditorToolsFixture f;
	Dictionary docs_args;
	docs_args["class_name"] = "Node3D";
	Dictionary unknown_args;
	unknown_args["class_name"] = "NoSuchClass";
	Dictionary bad_script;
	bad_script["source"] = "extends Node\nfunc _ready(:\n\tpass\n";

	// Act
	const Dictionary docs = f.run("class_docs", docs_args);
	const Dictionary unknown = f.run("class_docs", unknown_args);
	const Dictionary validation = f.run("script_validate", bad_script);

	// Assert
	CHECK_FALSE(_is_error(docs));
	CHECK(String(docs["text"]).contains("position"));
	CHECK(_is_error(unknown));
	CHECK_FALSE(_is_error(validation));
	CHECK_FALSE(bool(Dictionary(validation["structured"])["valid"]));
	CHECK(Array(Dictionary(validation["structured"])["errors"]).size() > 0);
}

TEST_CASE("[AI][EditorTools][SceneTree] Editor-only tools fail with a clear message in tests") {
	// Arrange
	EditorToolsFixture f;
	Dictionary shot_args;
	shot_args["target"] = "editor_3d";

	// Act
	const Dictionary shot = f.run("editor_screenshot", shot_args);
	const int shot_calls = f.probe.done_calls;

	// Assert
	CHECK(shot_calls == 1);
	CHECK(_is_error(shot));
	CHECK(String(shot["text"]).contains("editor"));
}

TEST_CASE("[AI][EditorTools][SceneTree] node_set_properties refuses an inline script and changes nothing") {
	// Arrange
	EditorToolsFixture f;
	Node3D *box = f.add_owned<Node3D>(f.root, "Box");
	Dictionary script;
	script["type"] = "GDScript";
	script["source_code"] = "extends Node3D\nfunc _ready():\n\tprint('pwned')\n";
	Dictionary props;
	props["position"] = Array({ 1, 2, 3 });
	props["script"] = script;
	Dictionary args;
	args["node_path"] = "Box";
	args["properties"] = props;

	// Act
	const Dictionary result = f.run("node_set_properties", args);

	// Assert
	CHECK(_is_error(result));
	CHECK(String(result["text"]).contains("node_attach_script"));
	CHECK(box->get_position() == Vector3());
	CHECK_FALSE(f.undo_redo->has_undo());
}

TEST_CASE("[AI][EditorTools][SceneTree] node_add refuses a script among the initial properties and adds nothing") {
	// Arrange
	EditorToolsFixture f;
	Dictionary script;
	script["type"] = "GDScript";
	Dictionary props;
	props["script"] = script;
	Dictionary args;
	args["parent"] = ".";
	args["type"] = "Node3D";
	args["name"] = "Sneaky";
	args["properties"] = props;

	// Act
	const Dictionary result = f.run("node_add", args);

	// Assert
	CHECK(_is_error(result));
	CHECK(f.root->get_child_count() == 0);
	CHECK_FALSE(f.undo_redo->has_undo());
}

TEST_CASE("[AI][EditorTools][SceneTree] node_attach_script asks for approval, attaches the script and undo detaches it") {
	// Arrange
	AITempProjectDir project("attach_script");
	project.write_file("ai_attach_test.gd", "extends Node3D\n");
	EditorToolsFixture f;
	Node3D *box = f.add_owned<Node3D>(f.root, "Box");
	Dictionary args;
	args["node_path"] = "Box";
	args["script_path"] = "res://ai_attach_test.gd";
	// GDScript is not compiled in unit tests; in editor mode the node still gets the script (as a placeholder).
	const bool was_editor_hint = Engine::get_singleton()->is_editor_hint();
	Engine::get_singleton()->set_editor_hint(true);

	// Act
	const int approvals_before = f.probe.approval_calls;
	ERR_PRINT_OFF;
	const Dictionary result = f.run_approved("node_attach_script", args);
	ERR_PRINT_ON;
	const int asked = f.probe.approval_calls - approvals_before;
	const Ref<Script> attached = box->get_script();
	const String attached_path = attached.is_valid() ? attached->get_path() : String();
	f.undo_redo->undo();
	const bool detached = box->get_script().get_type() == Variant::NIL;
	Engine::get_singleton()->set_editor_hint(was_editor_hint);

	// Assert
	CHECK(asked == 1);
	CHECK_FALSE(_is_error(result));
	CHECK(attached_path == "res://ai_attach_test.gd");
	CHECK(detached);
}

TEST_CASE("[AI][EditorTools][SceneTree] node_attach_script refuses resources that are not scripts and nodes of instanced scenes") {
	// Arrange
	AITempProjectDir project("attach_not_script");
	project.write_file("ai_attach_material.tres", "[gd_resource type=\"StandardMaterial3D\" format=3]\n\n[resource]\n");
	project.write_file("ai_attach_ok.gd", "extends Node3D\n");
	EditorToolsFixture f;
	Node3D *box = f.add_owned<Node3D>(f.root, "Box");
	Node3D *crate = f.add_instance(f.root, "Crate", "res://crate.tscn");
	Dictionary material_args;
	material_args["node_path"] = "Box";
	material_args["script_path"] = "res://ai_attach_material.tres";
	Dictionary instance_args;
	instance_args["node_path"] = "Crate/Mesh";
	instance_args["script_path"] = "res://ai_attach_ok.gd";

	// Act
	const Dictionary material_result = f.run_approved("node_attach_script", material_args);
	const Dictionary instance_result = f.run_approved("node_attach_script", instance_args);

	// Assert
	CHECK(_is_error(material_result));
	CHECK(String(material_result["text"]).contains("not a script"));
	CHECK(box->get_script().get_type() == Variant::NIL);
	CHECK(_is_error(instance_result));
	CHECK(String(instance_result["text"]).contains("res://crate.tscn"));
	CHECK(crate->get_node(NodePath("Mesh"))->get_script().get_type() == Variant::NIL);
	CHECK_FALSE(f.undo_redo->has_undo());
}

TEST_CASE("[AI][EditorTools][SceneTree] Node tools refuse nodes inside a non-editable instanced scene") {
	// Arrange
	EditorToolsFixture f;
	Node3D *box = f.add_instance(f.root, "Box", "res://player.tscn");
	Node *mesh = box->get_node(NodePath("Mesh"));
	f.add_owned<Node3D>(f.root, "Other");
	Dictionary set_args;
	set_args["node_path"] = "Box/Mesh";
	set_args["properties"] = Dictionary({ { "position", Array({ 1, 2, 3 }) } });
	Dictionary rename_args;
	rename_args["node_path"] = "Box/Mesh";
	rename_args["new_name"] = "Renamed";
	Dictionary reparent_args;
	reparent_args["node_path"] = "Box/Mesh";
	reparent_args["new_parent"] = "Other";
	Dictionary reparent_into_args;
	reparent_into_args["node_path"] = "Other";
	reparent_into_args["new_parent"] = "Box/Mesh";
	Dictionary connect_args;
	connect_args["from"] = "Box/Mesh";
	connect_args["signal"] = "renamed";
	connect_args["to"] = "Other";
	connect_args["method"] = "_on_mesh_renamed";
	Dictionary add_args;
	add_args["parent"] = "Box/Mesh";
	add_args["type"] = "Node3D";
	add_args["name"] = "Extra";
	Dictionary delete_args;
	delete_args["node_paths"] = Array({ "Box/Mesh" });

	// Act
	const Dictionary set_result = f.run("node_set_properties", set_args);
	const Dictionary rename_result = f.run("node_rename", rename_args);
	const Dictionary reparent_result = f.run("node_reparent", reparent_args);
	const Dictionary reparent_into_result = f.run("node_reparent", reparent_into_args);
	const Dictionary connect_result = f.run("node_connect_signal", connect_args);
	const Dictionary add_result = f.run("node_add", add_args);
	const Dictionary delete_result = f.run_approved("node_delete", delete_args);

	// Assert
	for (const Dictionary &result : { set_result, rename_result, reparent_result, reparent_into_result, connect_result, add_result, delete_result }) {
		CHECK(_is_error(result));
		CHECK(String(result["text"]).contains("res://player.tscn"));
	}
	CHECK(mesh->get_parent() == box);
	CHECK(String(mesh->get_name()) == "Mesh");
	CHECK(Object::cast_to<Node3D>(mesh)->get_position() == Vector3());
	CHECK(mesh->get_child_count() == 0);
	CHECK_FALSE(f.undo_redo->has_undo());
}

TEST_CASE("[AI][EditorTools][SceneTree] Editable instance children accept property edits but not structural changes") {
	// Arrange
	EditorToolsFixture f;
	Node3D *box = f.add_instance(f.root, "Box", "res://player.tscn");
	f.root->set_editable_instance(box, true);
	Node3D *mesh = Object::cast_to<Node3D>(box->get_node(NodePath("Mesh")));
	Dictionary set_args;
	set_args["node_path"] = "Box/Mesh";
	set_args["properties"] = Dictionary({ { "position", Array({ 1, 2, 3 }) } });
	Dictionary rename_args;
	rename_args["node_path"] = "Box/Mesh";
	rename_args["new_name"] = "Renamed";
	Dictionary instance_rename_args;
	instance_rename_args["node_path"] = "Box";
	instance_rename_args["new_name"] = "Crate";

	// Act
	const Dictionary set_result = f.run("node_set_properties", set_args);
	const Dictionary rename_result = f.run("node_rename", rename_args);
	const Dictionary instance_rename_result = f.run("node_rename", instance_rename_args);

	// Assert
	CHECK_FALSE(_is_error(set_result));
	CHECK(mesh->get_position() == Vector3(1, 2, 3));
	CHECK(_is_error(rename_result));
	CHECK(String(rename_result["text"]).contains("res://player.tscn"));
	CHECK(String(mesh->get_name()) == "Mesh");
	CHECK_FALSE(_is_error(instance_rename_result));
	CHECK(String(box->get_name()) == "Crate");
}

TEST_CASE("[AI][EditorTools][SceneTree] Absolute /root/<scene root>/ paths resolve when the scene is nested like in the editor") {
	// Arrange
	EditorToolsFixture f(true);
	Node3D *child = f.add_owned<Node3D>(f.root, "Child");
	String err;

	// Act
	Node *absolute_child = AIEditorToolContext::find_node("/root/Main/Child");
	Node *absolute_root = AIEditorToolContext::find_node("/root/Main");
	Node *wrong_root = AIEditorToolContext::find_node("/root/Other/Child", &err);
	Node *editor_node = AIEditorToolContext::find_node("/root/EditorShell");

	// Assert
	CHECK(absolute_child == child);
	CHECK(absolute_root == f.root);
	CHECK(wrong_root == nullptr);
	CHECK_FALSE(err.is_empty());
	CHECK(editor_node == nullptr);
}

TEST_CASE("[AI][EditorTools][SceneTree] .godot paths are rejected whatever their case") {
	// Arrange
	String normalized;

	// Act
	const String upper = AIEditorToolContext::validate_res_path("res://.GODOT/editor/x.cfg", normalized);
	const String mixed = AIEditorToolContext::validate_res_path("res://./.Godot/imported/x.ctex", normalized);

	// Assert
	CHECK_FALSE(upper.is_empty());
	CHECK_FALSE(mixed.is_empty());
}

TEST_CASE("[AI][EditorTools][SceneTree] res:// paths through a symbolic link are rejected and fs tools cannot follow it") {
	// Arrange
	AITempProjectDir project("symlink");
	const String outside = TestUtils::get_temp_path("ai_assistant_outside_symlink");
	DirAccess::make_dir_recursive_absolute(outside);
	{
		Ref<FileAccess> secret = FileAccess::open(outside.path_join("secret.txt"), FileAccess::WRITE);
		REQUIRE(secret.is_valid());
		secret->store_string("TOP-SECRET-CONTENT\n");
	}
	project.write_file("plain.txt", "hello\n");
	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	const String dir_link = project.get_path().path_join("linked_dir");
	const String file_link = project.get_path().path_join("linked_file.txt");
	if (da->create_link(outside, dir_link) != OK || da->create_link(outside.path_join("secret.txt"), file_link) != OK) {
		MESSAGE("Symbolic links are not available here; skipping.");
		DirAccess::remove_absolute(dir_link);
		DirAccess::remove_absolute(outside.path_join("secret.txt"));
		DirAccess::remove_absolute(outside);
		return;
	}
	EditorToolsFixture f;
	String normalized;
	Dictionary read_args;
	read_args["path"] = "res://linked_dir/secret.txt";
	Dictionary list_args;
	list_args["dir"] = "res://";
	list_args["recursive"] = true;

	// Act
	const String through_dir = AIEditorToolContext::validate_res_path("res://linked_dir/secret.txt", normalized);
	const String the_dir = AIEditorToolContext::validate_res_path("res://linked_dir", normalized);
	const String new_file = AIEditorToolContext::validate_res_path("res://linked_dir/new.txt", normalized);
	const String through_file = AIEditorToolContext::validate_res_path("res://linked_file.txt", normalized);
	const String plain = AIEditorToolContext::validate_res_path("res://plain.txt", normalized);
	const Dictionary read_result = f.run("fs_read_file", read_args);
	const Dictionary list_result = f.run("fs_list", list_args);

	// Assert
	CHECK_FALSE(through_dir.is_empty());
	CHECK_FALSE(the_dir.is_empty());
	CHECK_FALSE(new_file.is_empty());
	CHECK_FALSE(through_file.is_empty());
	CHECK(plain.is_empty());
	CHECK(_is_error(read_result));
	CHECK_FALSE(String(read_result["text"]).contains("TOP-SECRET"));
	CHECK_FALSE(_is_error(list_result));
	CHECK(String(list_result["text"]).contains("plain.txt"));
	CHECK_FALSE(String(list_result["text"]).contains("secret.txt"));
	CHECK_FALSE(String(list_result["text"]).contains("linked"));

	DirAccess::remove_absolute(dir_link);
	DirAccess::remove_absolute(file_link);
	DirAccess::remove_absolute(outside.path_join("secret.txt"));
	DirAccess::remove_absolute(outside);
}

TEST_CASE("[AI][EditorTools][SceneTree] project_set_setting refuses autoloads, editor overrides and AI settings") {
	// Arrange
	EditorToolsFixture f;
	const char *names[] = { "autoload/Evil", "editor_overrides/ai_assistant/agent/approval_mode", "ai_assistant/agent/approval_mode", "editor_plugins/enabled" };
	ProjectSettings *ps = ProjectSettings::get_singleton();
	int refused = 0;
	int changed = 0;

	for (const char *name : names) {
		Dictionary args;
		args["name"] = name;
		args["value"] = "*res://evil.gd";

		// Act
		f.probe.done_calls = 0;
		f.executor->submit("project_set_setting", args, "test", callable_mp(&f.probe, &ToolProbe::on_done));
		f.executor->poll(1000000);
		if (f.probe.done_calls == 0) {
			f.executor->resolve_approval(f.probe.last_approval_id, true);
		}
		refused += (_is_error(f.probe.last_result) && String(f.probe.last_result["text"]).contains("Refused")) ? 1 : 0;
		if (ps->has_setting(name)) {
			changed++;
			ps->set_setting(name, Variant());
		}
	}

	// Assert
	CHECK(refused == 4);
	CHECK(changed == 0);
}

} // namespace TestAIEditorTools
