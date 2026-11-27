/**************************************************************************/
/*  ai_runtime_variant.cpp                                                */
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

#include "ai_runtime_variant.h"

#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/math/math_funcs.h"
#include "core/object/class_db.h"
#include "core/variant/variant_parser.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

static constexpr int MAX_JSON_DEPTH = 5;
static constexpr int MAX_JSON_ITEMS = 64;

static double _snap(double p_value) {
	if (Math::is_nan(p_value) || Math::is_inf(p_value)) {
		return p_value;
	}
	return Math::snapped(p_value, 0.0001);
}

static Array _numbers(std::initializer_list<double> p_values) {
	Array arr;
	for (const double v : p_values) {
		arr.push_back(_snap(v));
	}
	return arr;
}

static Array _vec3(const Vector3 &p_v) {
	return _numbers({ p_v.x, p_v.y, p_v.z });
}

static Array _vec2(const Vector2 &p_v) {
	return _numbers({ p_v.x, p_v.y });
}

static Array _degrees3(const Vector3 &p_radians) {
	return _numbers({ Math::rad_to_deg(p_radians.x), Math::rad_to_deg(p_radians.y), Math::rad_to_deg(p_radians.z) });
}

Variant ai_runtime_to_json(const Variant &p_value, int p_depth) {
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::STRING:
			return p_value;
		case Variant::FLOAT:
			return _snap(p_value);
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			return String(p_value);
		case Variant::VECTOR2:
			return _vec2(p_value);
		case Variant::VECTOR2I: {
			const Vector2i v = p_value;
			return _numbers({ double(v.x), double(v.y) });
		}
		case Variant::VECTOR3:
			return _vec3(p_value);
		case Variant::VECTOR3I: {
			const Vector3i v = p_value;
			return _numbers({ double(v.x), double(v.y), double(v.z) });
		}
		case Variant::VECTOR4: {
			const Vector4 v = p_value;
			return _numbers({ v.x, v.y, v.z, v.w });
		}
		case Variant::VECTOR4I: {
			const Vector4i v = p_value;
			return _numbers({ double(v.x), double(v.y), double(v.z), double(v.w) });
		}
		case Variant::QUATERNION: {
			const Quaternion q = p_value;
			return _numbers({ q.x, q.y, q.z, q.w });
		}
		case Variant::PLANE: {
			const Plane p = p_value;
			return _numbers({ p.normal.x, p.normal.y, p.normal.z, p.d });
		}
		case Variant::RECT2:
		case Variant::RECT2I: {
			const Rect2 r = p_value;
			Dictionary d;
			d["position"] = _vec2(r.position);
			d["size"] = _vec2(r.size);
			return d;
		}
		case Variant::AABB: {
			const AABB box = p_value;
			Dictionary d;
			d["position"] = _vec3(box.position);
			d["size"] = _vec3(box.size);
			return d;
		}
		case Variant::COLOR:
			return "#" + Color(p_value).to_html(true);
		case Variant::BASIS: {
			const Basis b = p_value;
			Dictionary d;
			d["rotation_degrees"] = _degrees3(b.get_euler());
			d["scale"] = _vec3(b.get_scale());
			return d;
		}
		case Variant::TRANSFORM3D: {
			const Transform3D t = p_value;
			Dictionary d;
			d["origin"] = _vec3(t.origin);
			d["rotation_degrees"] = _degrees3(t.basis.get_euler());
			d["scale"] = _vec3(t.basis.get_scale());
			return d;
		}
		case Variant::TRANSFORM2D: {
			const Transform2D t = p_value;
			Dictionary d;
			d["origin"] = _vec2(t.get_origin());
			d["rotation_degrees"] = _snap(Math::rad_to_deg(t.get_rotation()));
			d["scale"] = _vec2(t.get_scale());
			return d;
		}
		case Variant::OBJECT: {
			Object *obj = p_value.get_validated_object();
			if (!obj) {
				return Variant();
			}
			Dictionary d;
			d["type"] = obj->get_class();
			if (const Node *node = Object::cast_to<Node>(obj)) {
				if (node->is_inside_tree()) {
					d["path"] = String(node->get_path());
				} else {
					d["name"] = String(node->get_name());
				}
			} else if (const Resource *res = Object::cast_to<Resource>(obj)) {
				if (!res->get_path().is_empty()) {
					d["path"] = res->get_path();
				}
				if (!res->get_name().is_empty()) {
					d["name"] = res->get_name();
				}
			}
			return d;
		}
		case Variant::DICTIONARY: {
			const Dictionary src = p_value;
			if (p_depth >= MAX_JSON_DEPTH) {
				return vformat("<Dictionary with %d entries>", src.size());
			}
			Dictionary d;
			int count = 0;
			for (const KeyValue<Variant, Variant> &E : src) {
				if (count++ >= MAX_JSON_ITEMS) {
					d["..."] = vformat("%d more entries", src.size() - MAX_JSON_ITEMS);
					break;
				}
				d[String(E.key)] = ai_runtime_to_json(E.value, p_depth + 1);
			}
			return d;
		}
		case Variant::PACKED_BYTE_ARRAY: {
			Dictionary d;
			d["type"] = "PackedByteArray";
			d["size"] = PackedByteArray(p_value).size();
			return d;
		}
		default:
			break;
	}
	if (p_value.is_array()) {
		const Array src = p_value;
		if (p_depth >= MAX_JSON_DEPTH) {
			return vformat("<Array with %d items>", src.size());
		}
		Array arr;
		for (int i = 0; i < MIN(src.size(), MAX_JSON_ITEMS); i++) {
			arr.push_back(ai_runtime_to_json(src[i], p_depth + 1));
		}
		if (src.size() > MAX_JSON_ITEMS) {
			arr.push_back(vformat("... %d more items", src.size() - MAX_JSON_ITEMS));
		}
		return arr;
	}
	String text;
	VariantWriter::write_to_string(p_value, text);
	return text;
}

static bool _is_number(const Variant &p_value) {
	return p_value.get_type() == Variant::INT || p_value.get_type() == Variant::FLOAT;
}

static int _component_count(Variant::Type p_type) {
	switch (p_type) {
		case Variant::VECTOR2:
		case Variant::VECTOR2I:
			return 2;
		case Variant::VECTOR3:
		case Variant::VECTOR3I:
			return 3;
		case Variant::VECTOR4:
		case Variant::VECTOR4I:
		case Variant::QUATERNION:
		case Variant::PLANE:
		case Variant::RECT2:
		case Variant::RECT2I:
			return 4;
		default:
			return 0;
	}
}

// [x, y, ...] or { "x": .., "y": .. } into a vector-like type.
static String _to_components(const Variant &p_json, Variant::Type p_type, Variant &r_value) {
	const int count = _component_count(p_type);
	Array values;
	if (p_json.get_type() == Variant::ARRAY) {
		values = p_json;
	} else if (p_json.get_type() == Variant::DICTIONARY) {
		const Dictionary d = p_json;
		static const char *keys[] = { "x", "y", "z", "w" };
		for (int i = 0; i < count; i++) {
			if (!d.has(keys[i])) {
				return vformat("expected an object with keys x, y%s for %s", count > 2 ? (count > 3 ? ", z, w" : ", z") : "", Variant::get_type_name(p_type));
			}
			values.push_back(d[keys[i]]);
		}
	} else {
		return vformat("expected an array of %d numbers for %s", count, Variant::get_type_name(p_type));
	}
	if (values.size() != count) {
		return vformat("expected %d numbers for %s, got %d", count, Variant::get_type_name(p_type), values.size());
	}
	Vector<Variant> args;
	for (int i = 0; i < count; i++) {
		if (!_is_number(values[i])) {
			return vformat("expected numbers for %s", Variant::get_type_name(p_type));
		}
		// Integer vectors are built from ints; float vectors from floats.
		const bool int_type = p_type == Variant::VECTOR2I || p_type == Variant::VECTOR3I || p_type == Variant::VECTOR4I || p_type == Variant::RECT2I;
		args.push_back(int_type ? Variant(int64_t(Math::round(double(values[i])))) : Variant(double(values[i])));
	}
	Vector<const Variant *> argptrs;
	for (int i = 0; i < args.size(); i++) {
		argptrs.push_back(&args[i]);
	}
	Callable::CallError ce;
	Variant::construct(p_type, r_value, argptrs.ptrw(), argptrs.size(), ce);
	if (ce.error != Callable::CallError::CALL_OK) {
		return vformat("could not build %s from %s", Variant::get_type_name(p_type), String(p_json));
	}
	return String();
}

// Strings in Godot's text format ("Transform3D(1, 0, ...)"). Objects and resources are refused: parsing them
// would create objects from model input.
static String _parse_text(const String &p_text, Variant::Type p_type, Variant &r_value) {
	if (p_text.contains("Object(") || p_text.contains("Resource(") || p_text.contains("Callable(") || p_text.contains("Signal(")) {
		return "objects cannot be created from text";
	}
	VariantParser::StreamString ss;
	ss.s = p_text;
	String err_str;
	int err_line = 0;
	Variant parsed;
	if (VariantParser::parse(&ss, parsed, err_str, err_line) != OK) {
		return vformat("could not parse '%s' as %s", p_text, Variant::get_type_name(p_type));
	}
	if (parsed.get_type() != p_type) {
		return vformat("'%s' is a %s, not a %s", p_text, Variant::get_type_name(parsed.get_type()), Variant::get_type_name(p_type));
	}
	r_value = parsed;
	return String();
}

static String _to_object(const Variant &p_json, PropertyHint p_hint, const String &p_hint_string, Variant &r_value) {
	if (p_json.get_type() == Variant::NIL) {
		r_value = Variant();
		return String();
	}
	if (p_json.get_type() != Variant::STRING) {
		return "expected null, a res:// resource path or an absolute node path (/root/...)";
	}
	const String path = p_json;
	if (path.begins_with("/root")) {
		SceneTree *tree = SceneTree::get_singleton();
		Node *node = tree && tree->get_root() ? tree->get_root()->get_node_or_null(NodePath(path)) : nullptr;
		if (!node) {
			return "node not found: " + path;
		}
		r_value = node;
		return String();
	}
	if (!path.begins_with("res://")) {
		return "expected null, a res:// resource path or an absolute node path (/root/...)";
	}
	const String type = ResourceLoader::get_resource_type(path);
	if (type.is_empty()) {
		return "resource not found: " + path;
	}
	if (ClassDB::is_parent_class(type, "Script")) {
		return "scripts cannot be assigned at runtime by the AI bridge";
	}
	if (p_hint == PROPERTY_HINT_RESOURCE_TYPE && !p_hint_string.is_empty()) {
		bool ok = false;
		for (const String &cls : p_hint_string.split(",")) {
			ok = ok || ClassDB::is_parent_class(type, cls.strip_edges());
		}
		if (!ok) {
			return vformat("%s is a %s, expected %s", path, type, p_hint_string);
		}
	}
	const Ref<Resource> res = ResourceLoader::load(path);
	if (res.is_null()) {
		return "could not load " + path;
	}
	r_value = res;
	return String();
}

String ai_runtime_from_json(const Variant &p_json, Variant::Type p_type, PropertyHint p_hint, const String &p_hint_string, Variant &r_value) {
	if (p_type == Variant::NIL) {
		r_value = p_json;
		return String();
	}
	if (p_type == Variant::OBJECT) {
		return _to_object(p_json, p_hint, p_hint_string, r_value);
	}
	if (p_json.get_type() == p_type) {
		r_value = p_json;
		return String();
	}
	switch (p_type) {
		case Variant::BOOL:
			if (_is_number(p_json)) {
				r_value = bool(p_json);
				return String();
			}
			break;
		case Variant::INT:
			if (p_json.get_type() == Variant::FLOAT || p_json.get_type() == Variant::BOOL) {
				r_value = int64_t(Math::round(double(p_json)));
				return String();
			}
			if (p_json.get_type() == Variant::STRING && p_hint == PROPERTY_HINT_ENUM) {
				// "Name:value,Other" or "Name,Other" (implicit values).
				int64_t next = 0;
				for (const String &entry : p_hint_string.split(",")) {
					const String name = entry.get_slicec(':', 0).strip_edges();
					const int64_t value = entry.contains_char(':') ? entry.get_slicec(':', 1).to_int() : next;
					next = value + 1;
					if (name.nocasecmp_to(String(p_json)) == 0) {
						r_value = value;
						return String();
					}
				}
				return vformat("'%s' is not one of: %s", String(p_json), p_hint_string);
			}
			if (p_json.get_type() == Variant::STRING && String(p_json).is_valid_int()) {
				r_value = String(p_json).to_int();
				return String();
			}
			break;
		case Variant::FLOAT:
			if (_is_number(p_json)) {
				r_value = double(p_json);
				return String();
			}
			if (p_json.get_type() == Variant::STRING && String(p_json).is_valid_float()) {
				r_value = String(p_json).to_float();
				return String();
			}
			break;
		case Variant::STRING:
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			if (p_json.get_type() == Variant::STRING || p_json.get_type() == Variant::STRING_NAME || p_json.get_type() == Variant::NODE_PATH) {
				r_value = p_type == Variant::STRING ? Variant(String(p_json)) : (p_type == Variant::STRING_NAME ? Variant(StringName(String(p_json))) : Variant(NodePath(String(p_json))));
				return String();
			}
			break;
		case Variant::COLOR:
			if (p_json.get_type() == Variant::STRING) {
				const String s = p_json;
				if (!Color::html_is_valid(s) && Color::named(s, Color(-1, -1, -1)) == Color(-1, -1, -1)) {
					return vformat("'%s' is not a color (use \"#rrggbb\", \"#rrggbbaa\", a color name or [r, g, b, a])", s);
				}
				r_value = Color::from_string(s, Color());
				return String();
			}
			if (p_json.get_type() == Variant::ARRAY) {
				const Array a = p_json;
				if (a.size() < 3 || a.size() > 4) {
					return "expected [r, g, b] or [r, g, b, a] with values from 0 to 1";
				}
				for (const Variant &v : a) {
					if (!_is_number(v)) {
						return "expected [r, g, b] or [r, g, b, a] with values from 0 to 1";
					}
				}
				r_value = Color(a[0], a[1], a[2], a.size() == 4 ? float(a[3]) : 1.0f);
				return String();
			}
			if (p_json.get_type() == Variant::DICTIONARY) {
				const Dictionary d = p_json;
				r_value = Color(d.get("r", 0.0), d.get("g", 0.0), d.get("b", 0.0), d.get("a", 1.0));
				return String();
			}
			break;
		case Variant::ARRAY:
		case Variant::DICTIONARY:
			break; // Same type only (handled above).
		default:
			if (_component_count(p_type) > 0 && p_json.get_type() != Variant::STRING) {
				return _to_components(p_json, p_type, r_value);
			}
			if (p_type >= Variant::PACKED_BYTE_ARRAY && p_type < Variant::VARIANT_MAX && p_json.get_type() == Variant::ARRAY) {
				const Variant arr = p_json;
				const Variant *argptr = &arr;
				Callable::CallError ce;
				Variant::construct(p_type, r_value, &argptr, 1, ce);
				if (ce.error == Callable::CallError::CALL_OK) {
					return String();
				}
				return vformat("could not convert the array to %s", Variant::get_type_name(p_type));
			}
			if (p_json.get_type() == Variant::STRING) {
				return _parse_text(p_json, p_type, r_value);
			}
			break;
	}
	return vformat("cannot convert %s to %s", Variant::get_type_name(p_json.get_type()), Variant::get_type_name(p_type));
}

String ai_runtime_json_to_property(Object *p_object, const String &p_property, const Variant &p_json, Variant &r_value) {
	ERR_FAIL_NULL_V(p_object, "no object");
	const NodePath path = NodePath(p_property).get_as_property_path();
	const Vector<StringName> names = path.get_subnames();
	if (names.is_empty()) {
		return "empty property name";
	}
	List<PropertyInfo> props;
	p_object->get_property_list(&props);
	const PropertyInfo *info = nullptr;
	for (const PropertyInfo &pi : props) {
		if (pi.name == names[0]) {
			info = &pi;
			break;
		}
	}
	if (names.size() == 1) {
		if (!info) {
			bool valid = false;
			const Variant current = p_object->get(names[0], &valid);
			if (!valid) {
				return vformat("%s has no property '%s'", p_object->get_class(), p_property);
			}
			return ai_runtime_from_json(p_json, current.get_type(), PROPERTY_HINT_NONE, String(), r_value);
		}
		return ai_runtime_from_json(p_json, info->type, info->hint, info->hint_string, r_value);
	}
	// "position:x": the type of the current sub-value decides.
	bool valid = false;
	const Variant current = p_object->get_indexed(names, &valid);
	if (!valid) {
		return vformat("%s has no property '%s'", p_object->get_class(), p_property);
	}
	return ai_runtime_from_json(p_json, current.get_type(), PROPERTY_HINT_NONE, String(), r_value);
}
