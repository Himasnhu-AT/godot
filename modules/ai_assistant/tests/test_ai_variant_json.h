/**************************************************************************/
/*  test_ai_variant_json.h                                                */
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

#include "../editor/tools/ai_variant_json.h"
#include "support/temp_project_dir.h"

#include "scene/3d/mesh_instance_3d.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/material.h"
#include "tests/test_macros.h"

namespace TestAIVariantJSON {

TEST_CASE("[AI][VariantJSON] Vector3 converts from an array and from an object") {
	// Arrange
	const Array as_array = { 1, 2.5, -3 };
	Dictionary as_object;
	as_object["x"] = 1;
	as_object["y"] = 2.5;
	as_object["z"] = -3;
	Variant from_array;
	Variant from_object;

	// Act
	const String err_array = ai_json_to_variant(as_array, Variant::VECTOR3, PROPERTY_HINT_NONE, String(), from_array);
	const String err_object = ai_json_to_variant(as_object, Variant::VECTOR3, PROPERTY_HINT_NONE, String(), from_object);

	// Assert
	CHECK(err_array.is_empty());
	CHECK(err_object.is_empty());
	CHECK(from_array == Variant(Vector3(1, 2.5, -3)));
	CHECK(from_object == Variant(Vector3(1, 2.5, -3)));
}

TEST_CASE("[AI][VariantJSON] Color converts from hex, array and object forms") {
	// Arrange
	Dictionary rgba;
	rgba["r"] = 0;
	rgba["g"] = 0;
	rgba["b"] = 1;
	rgba["a"] = 0.5;
	Variant from_hex;
	Variant from_array;
	Variant from_object;

	// Act
	const String e1 = ai_json_to_variant("#ff0000", Variant::COLOR, PROPERTY_HINT_NONE, String(), from_hex);
	const String e2 = ai_json_to_variant(Array({ 0, 1, 0 }), Variant::COLOR, PROPERTY_HINT_NONE, String(), from_array);
	const String e3 = ai_json_to_variant(rgba, Variant::COLOR, PROPERTY_HINT_NONE, String(), from_object);

	// Assert
	CHECK((e1 + e2 + e3).is_empty());
	CHECK(Color(from_hex).is_equal_approx(Color(1, 0, 0, 1)));
	CHECK(Color(from_array).is_equal_approx(Color(0, 1, 0, 1)));
	CHECK(Color(from_object).is_equal_approx(Color(0, 0, 1, 0.5)));
}

TEST_CASE("[AI][VariantJSON] Malformed vector is rejected with a message") {
	// Arrange
	Variant value;

	// Act
	const String err_text = ai_json_to_variant("abc", Variant::VECTOR3, PROPERTY_HINT_NONE, String(), value);
	const String err_short = ai_json_to_variant(Array({ 1, 2 }), Variant::VECTOR3, PROPERTY_HINT_NONE, String(), value);

	// Assert
	CHECK_FALSE(err_text.is_empty());
	CHECK_FALSE(err_short.is_empty());
}

TEST_CASE("[AI][VariantJSON] Godot literal string converts to the exact target type") {
	// Arrange
	Variant value;

	// Act
	const String err = ai_json_to_variant("Vector2(3, 4)", Variant::VECTOR2, PROPERTY_HINT_NONE, String(), value);

	// Assert
	CHECK(err.is_empty());
	CHECK(value == Variant(Vector2(3, 4)));
}

TEST_CASE("[AI][VariantJSON] Transform3D survives a round trip through JSON") {
	// Arrange
	const Transform3D original(Basis::from_euler(Vector3(0.1, 0.2, 0.3)), Vector3(4, 5, 6));
	Variant back;

	// Act
	const Variant json = ai_variant_to_json(original);
	const String err = ai_json_to_variant(json, Variant::TRANSFORM3D, PROPERTY_HINT_NONE, String(), back);

	// Assert
	CHECK(err.is_empty());
	CHECK(Transform3D(back).is_equal_approx(original));
}

TEST_CASE("[AI][VariantJSON] Reported values use arrays for vectors and hex for colors") {
	// Act
	const Variant vec = ai_variant_to_json(Vector3(1, 2, 3));
	const Variant col = ai_variant_to_json(Color(1, 0, 0));
	const Variant path = ai_variant_to_json(NodePath("A/B"));

	// Assert
	REQUIRE(vec.get_type() == Variant::ARRAY);
	CHECK(Array(vec).size() == 3);
	CHECK(double(Array(vec)[2]) == 3.0);
	CHECK(String(col) == "#ff0000ff");
	CHECK(String(path) == "A/B");
}

TEST_CASE("[AI][VariantJSON][SceneTree] Enum property converts from its name") {
	// Arrange
	Node *node = memnew(Node);
	Variant value;

	// Act
	const String err = ai_json_to_property(node, "process_mode", "always", value);

	// Assert
	CHECK(err.is_empty());
	CHECK(int(value) == Node::PROCESS_MODE_ALWAYS);
	memdelete(node);
}

TEST_CASE("[AI][VariantJSON][SceneTree] Resource object creates the resource with nested values") {
	// Arrange
	MeshInstance3D *mi = memnew(MeshInstance3D);
	Dictionary mesh;
	mesh["type"] = "BoxMesh";
	mesh["size"] = Array({ 1, 2, 3 });
	Dictionary material;
	material["type"] = "StandardMaterial3D";
	material["albedo_color"] = "#00ff00";
	mesh["material"] = material;
	Variant value;

	// Act
	const String err = ai_json_to_property(mi, "mesh", mesh, value);

	// Assert
	CHECK(err.is_empty());
	Ref<BoxMesh> box = value;
	REQUIRE(box.is_valid());
	CHECK(box->get_size() == Vector3(1, 2, 3));
	Ref<StandardMaterial3D> mat = box->get_material();
	REQUIRE(mat.is_valid());
	CHECK(mat->get_albedo().is_equal_approx(Color(0, 1, 0)));
	memdelete(mi);
}

TEST_CASE("[AI][VariantJSON][SceneTree] Non-resource class or wrong resource type is rejected") {
	// Arrange
	MeshInstance3D *mi = memnew(MeshInstance3D);
	Dictionary node_type;
	node_type["type"] = "Node3D";
	Dictionary wrong_resource;
	wrong_resource["type"] = "StandardMaterial3D";
	Variant value;

	// Act
	const String err_node = ai_json_to_property(mi, "mesh", node_type, value);
	const String err_wrong = ai_json_to_property(mi, "mesh", wrong_resource, value);
	const String err_missing = ai_json_to_property(mi, "no_such_property", 1, value);

	// Assert
	CHECK_FALSE(err_node.is_empty());
	CHECK_FALSE(err_wrong.is_empty());
	CHECK_FALSE(err_missing.is_empty());
	memdelete(mi);
}

TEST_CASE("[AI][VariantJSON][SceneTree] The script property is refused, inline or nested in a resource") {
	// Arrange
	Node *node = memnew(Node);
	MeshInstance3D *mi = memnew(MeshInstance3D);
	Dictionary script;
	script["type"] = "GDScript";
	script["source_code"] = "extends Node\n";
	Dictionary mesh;
	mesh["type"] = "BoxMesh";
	mesh["script"] = script;
	Variant value;

	// Act
	const String err_node = ai_json_to_property(node, "script", script, value);
	const String err_null = ai_json_to_property(node, "script", Variant(), value);
	const String err_nested = ai_json_to_property(mi, "mesh", mesh, value);

	// Assert
	CHECK_FALSE(err_node.is_empty());
	CHECK_FALSE(err_null.is_empty());
	CHECK_FALSE(err_nested.is_empty());
	memdelete(mi);
	memdelete(node);
}

TEST_CASE("[AI][VariantJSON] Inline Script, GDExtension and PackedScene resources are refused") {
	// Arrange
	Dictionary gdscript;
	gdscript["type"] = "GDScript";
	Dictionary gdextension;
	gdextension["type"] = "GDExtension";
	Dictionary packed_scene;
	packed_scene["type"] = "PackedScene";
	Dictionary material;
	material["type"] = "StandardMaterial3D";
	Variant value;

	// Act
	const String err_script = ai_json_to_variant(gdscript, Variant::OBJECT, PROPERTY_HINT_RESOURCE_TYPE, "Resource", value);
	const String err_untyped = ai_json_to_variant(gdscript, Variant::OBJECT, PROPERTY_HINT_NONE, String(), value);
	const String err_extension = ai_json_to_variant(gdextension, Variant::OBJECT, PROPERTY_HINT_RESOURCE_TYPE, "Resource", value);
	const String err_scene = ai_json_to_variant(packed_scene, Variant::OBJECT, PROPERTY_HINT_RESOURCE_TYPE, "PackedScene", value);
	const String err_material = ai_json_to_variant(material, Variant::OBJECT, PROPERTY_HINT_RESOURCE_TYPE, "Material", value);

	// Assert
	CHECK_FALSE(err_script.is_empty());
	CHECK_FALSE(err_untyped.is_empty());
	CHECK_FALSE(err_extension.is_empty());
	CHECK_FALSE(err_scene.is_empty());
	CHECK(err_material.is_empty());
}

TEST_CASE("[AI][VariantJSON] Script-typed properties are refused") {
	// Arrange
	Variant value;

	// Act
	const String err_typed = ai_json_to_variant(Variant(), Variant::OBJECT, PROPERTY_HINT_RESOURCE_TYPE, "Script", value);
	const String err_subclass = ai_json_to_variant(Variant(), Variant::OBJECT, PROPERTY_HINT_RESOURCE_TYPE, "Texture2D,GDScript", value);

	// Assert
	CHECK_FALSE(err_typed.is_empty());
	CHECK_FALSE(err_subclass.is_empty());
}

TEST_CASE("[AI][VariantJSON][SceneTree] A res:// script is refused as a resource or Variant value") {
	// Arrange
	AITempProjectDir project("variant_json_script");
	project.write_file("ai_vj_script.gd", "extends Node\n");
	Node *node = memnew(Node);
	node->set_meta("payload", Ref<Resource>(memnew(Resource)));
	Variant value;

	// Act
	ERR_PRINT_OFF; // GDScript is not compiled in unit tests.
	const String err_resource = ai_json_to_variant("res://ai_vj_script.gd", Variant::OBJECT, PROPERTY_HINT_RESOURCE_TYPE, "Resource", value);
	const String err_meta = ai_json_to_property(node, "metadata/payload", "res://ai_vj_script.gd", value);
	ERR_PRINT_ON;

	// Assert
	CHECK_FALSE(err_resource.is_empty());
	CHECK_FALSE(err_meta.is_empty());
	memdelete(node);
}

} // namespace TestAIVariantJSON
