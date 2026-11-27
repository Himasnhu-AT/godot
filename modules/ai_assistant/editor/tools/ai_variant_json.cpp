/**************************************************************************/
/*  ai_variant_json.cpp                                                   */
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

#include "ai_variant_json.h"

#include "ai_tool_context.h"

#include "core/core_string_names.h"
#include "core/io/resource_loader.h"
#include "core/math/math_funcs.h"
#include "core/object/class_db.h"
#include "core/variant/variant_parser.h"
#include "scene/main/node.h"

static constexpr int MAX_JSON_DEPTH = 6;
static constexpr int MAX_JSON_ITEMS = 256;

static bool _is_number(const Variant &p_value) {
	return p_value.get_type() == Variant::INT || p_value.get_type() == Variant::FLOAT;
}

// Reads p_count numbers from [a, b, ...] or { "<key0>": a, ... }. p_min_count allows optional trailing
// components (Color alpha), which keep the values already in r_values.
static String _read_components(const Variant &p_json, const char *p_keys, int p_count, int p_min_count, double *r_values) {
	if (p_json.get_type() == Variant::ARRAY) {
		const Array arr = p_json;
		if (arr.size() < p_min_count || arr.size() > p_count) {
			return vformat("expected an array of %d numbers", p_count);
		}
		for (int i = 0; i < arr.size(); i++) {
			if (!_is_number(arr[i])) {
				return "array items must be numbers";
			}
			r_values[i] = arr[i];
		}
		return String();
	}
	if (p_json.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_json;
		for (int i = 0; i < p_count; i++) {
			const String key = String::chr(p_keys[i]);
			if (!dict.has(key)) {
				if (i < p_min_count) {
					return "missing key '" + key + "'";
				}
				continue;
			}
			if (!_is_number(dict[key])) {
				return "'" + key + "' must be a number";
			}
			r_values[i] = dict[key];
		}
		return String();
	}
	return vformat("expected an array of %d numbers or an object with keys '%s'", p_count, String(p_keys).substr(0, p_count));
}

// Godot literal syntax ("Vector3(1, 2, 3)"), only for the exact target type so no object is ever constructed.
static bool _parse_literal(const String &p_text, Variant::Type p_type, Variant &r_value) {
	const String text = p_text.strip_edges();
	if (!text.begins_with(Variant::get_type_name(p_type) + "(")) {
		return false;
	}
	VariantParser::StreamString ss;
	ss.s = text;
	String err;
	int line = 0;
	Variant parsed;
	if (VariantParser::parse(&ss, parsed, err, line) != OK || parsed.get_type() != p_type) {
		return false;
	}
	r_value = parsed;
	return true;
}

static String _normalize_enum_name(const String &p_name) {
	return p_name.strip_edges().to_lower().replace_chars(" -", '_');
}

static String _enum_from_name(const String &p_name, const String &p_hint_string, int64_t &r_value) {
	const String wanted = _normalize_enum_name(p_name);
	int64_t next_value = 0;
	Vector<String> names;
	for (const String &item : p_hint_string.split(",")) {
		const String name = item.get_slicec(':', 0).strip_edges();
		int64_t value = next_value;
		if (item.contains(":")) {
			value = item.get_slicec(':', 1).strip_edges().to_int();
		}
		next_value = value + 1;
		names.push_back(name);
		const String normalized = _normalize_enum_name(name);
		if (normalized == wanted || wanted.ends_with("_" + normalized)) {
			r_value = value;
			return String();
		}
	}
	return "unknown value '" + p_name + "', expected one of: " + String(", ").join(names);
}

// Flags hint strings are "A,B,C" (bits 1, 2, 4) or "A:1,B:4".
static String _flag_from_name(const String &p_name, const String &p_hint_string, int64_t &r_bit) {
	const String wanted = _normalize_enum_name(p_name);
	const Vector<String> items = p_hint_string.split(",");
	for (int i = 0; i < items.size(); i++) {
		const String name = items[i].get_slicec(':', 0).strip_edges();
		if (_normalize_enum_name(name) == wanted) {
			r_bit = items[i].contains(":") ? items[i].get_slicec(':', 1).strip_edges().to_int() : (int64_t(1) << i);
			return String();
		}
	}
	return "unknown flag '" + p_name + "', expected some of: " + p_hint_string;
}

static Variant _num_or_string(double p_value) {
	if (Math::is_nan(p_value)) {
		return "nan";
	}
	if (Math::is_inf(p_value)) {
		return p_value > 0 ? "inf" : "-inf";
	}
	return p_value;
}

bool ai_is_code_class(const StringName &p_class) {
	return ClassDB::is_parent_class(p_class, "Script") || ClassDB::is_parent_class(p_class, "GDExtension");
}

static const char *CODE_REFUSED = "scripts and other code cannot be set from property values; create the script with script_create and attach it with node_attach_script (asks for approval)";

// Whether a property typed with p_hint_string ("Texture2D,Script") would hold code.
static bool _hint_allows_code(PropertyHint p_hint, const String &p_hint_string) {
	if (p_hint != PROPERTY_HINT_RESOURCE_TYPE) {
		return false;
	}
	for (const String &cls : p_hint_string.split(",", false)) {
		if (ai_is_code_class(cls.strip_edges())) {
			return true;
		}
	}
	return false;
}

// Inline { "type": X } creation: any Resource class except code and scenes (packed scenes can embed scripts; existing
// scene files are loaded with "res://..." or node_instantiate_scene instead).
static String _check_inline_class(const String &p_type) {
	if (!ClassDB::class_exists(p_type) || !ClassDB::is_parent_class(p_type, "Resource")) {
		return "'" + p_type + "' is not a Resource class";
	}
	if (ai_is_code_class(p_type)) {
		return "'" + p_type + "' cannot be created inline: " + CODE_REFUSED;
	}
	if (ClassDB::is_parent_class(p_type, "PackedScene")) {
		return "'" + p_type + "' cannot be created inline; save the scene to a file and use \"res://...\" or node_instantiate_scene";
	}
	return String();
}

static bool _resource_matches_hint(const Ref<Resource> &p_res, PropertyHint p_hint, const String &p_hint_string) {
	if (p_hint != PROPERTY_HINT_RESOURCE_TYPE || p_hint_string.is_empty()) {
		return true;
	}
	for (const String &cls : p_hint_string.split(",", false)) {
		if (p_res->is_class(cls.strip_edges())) {
			return true;
		}
	}
	return false;
}

static String _json_to_object(const Variant &p_json, PropertyHint p_hint, const String &p_hint_string, int p_depth, Variant &r_value) {
	if (_hint_allows_code(p_hint, p_hint_string)) {
		return CODE_REFUSED;
	}
	if (p_json.get_type() == Variant::NIL) {
		r_value = Variant();
		return String();
	}
	String path;
	if (p_json.get_type() == Variant::STRING) {
		path = p_json;
	} else if (p_json.get_type() == Variant::DICTIONARY && Dictionary(p_json).has("path") && !Dictionary(p_json).has("type")) {
		path = Dictionary(p_json)["path"];
	}
	if (p_hint == PROPERTY_HINT_NODE_TYPE && p_json.get_type() == Variant::STRING) {
		String err;
		Node *node = AIEditorToolContext::find_node(path, &err);
		if (!node) {
			return err;
		}
		r_value = node;
		return String();
	}
	if (!path.is_empty()) {
		String res_path;
		const String err = AIEditorToolContext::validate_res_path(path, res_path);
		if (!err.is_empty()) {
			return err;
		}
		if (!ResourceLoader::exists(res_path)) {
			return "resource not found: '" + res_path + "'";
		}
		Ref<Resource> res = ResourceLoader::load(res_path);
		if (res.is_null()) {
			return "failed to load '" + res_path + "'";
		}
		if (ai_is_code_class(res->get_class_name())) {
			return "'" + res_path + "' is a " + res->get_class() + ": " + CODE_REFUSED;
		}
		if (!_resource_matches_hint(res, p_hint, p_hint_string)) {
			return "'" + res_path + "' is a " + res->get_class() + ", expected " + p_hint_string;
		}
		r_value = res;
		return String();
	}
	if (p_json.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_json;
		const String type = dict.get("type", String());
		if (type.is_empty()) {
			return "expected \"res://...\" or { \"type\": \"ClassName\", ...properties }";
		}
		const String class_err = _check_inline_class(type);
		if (!class_err.is_empty()) {
			return class_err;
		}
		if (!ClassDB::can_instantiate(type)) {
			return "'" + type + "' cannot be instantiated (abstract or not exposed)";
		}
		Ref<Resource> res = Object::cast_to<Resource>(ClassDB::instantiate(type));
		ERR_FAIL_COND_V(res.is_null(), "failed to create " + type);
		if (!_resource_matches_hint(res, p_hint, p_hint_string)) {
			return "'" + type + "' is not a valid type here, expected " + p_hint_string;
		}
		if (p_depth >= MAX_JSON_DEPTH) {
			return "resource nesting is too deep";
		}
		for (const KeyValue<Variant, Variant> &E : dict) {
			if (String(E.key) == "type") {
				continue;
			}
			Variant value;
			const String err = ai_json_to_property(res.ptr(), String(E.key), E.value, value);
			if (!err.is_empty()) {
				return type + "." + String(E.key) + ": " + err;
			}
			res->set(String(E.key), value);
		}
		r_value = res;
		return String();
	}
	return "expected \"res://...\", null or { \"type\": \"ClassName\", ...properties }";
}

static String _json_to_variant(const Variant &p_json, Variant::Type p_type, PropertyHint p_hint, const String &p_hint_string, int p_depth, Variant &r_value);

static String _json_to_array(const Variant &p_json, PropertyHint p_hint, const String &p_hint_string, int p_depth, Variant &r_value) {
	if (p_json.get_type() != Variant::ARRAY) {
		return "expected an array";
	}
	const Array in = p_json;
	Variant::Type elem_type = Variant::NIL;
	PropertyHint elem_hint = PROPERTY_HINT_NONE;
	String elem_hint_string;
	StringName elem_class;
	if (p_hint == PROPERTY_HINT_ARRAY_TYPE && !p_hint_string.is_empty()) {
		// Either "int" / "Texture2D", or "<type>[/<hint>]:<hint_string>".
		if (p_hint_string.contains(":")) {
			const String head = p_hint_string.get_slicec(':', 0);
			elem_type = Variant::Type(head.get_slicec('/', 0).to_int());
			if (head.contains("/")) {
				elem_hint = PropertyHint(head.get_slicec('/', 1).to_int());
			}
			elem_hint_string = p_hint_string.substr(p_hint_string.find(":") + 1);
			if (elem_type == Variant::OBJECT && elem_hint == PROPERTY_HINT_RESOURCE_TYPE) {
				elem_class = elem_hint_string.get_slicec(',', 0);
			}
		} else {
			elem_type = Variant::get_type_by_name(p_hint_string);
			if (elem_type == Variant::VARIANT_MAX) {
				elem_type = Variant::OBJECT;
				elem_class = p_hint_string;
				if (ClassDB::is_parent_class(p_hint_string, "Resource")) {
					elem_hint = PROPERTY_HINT_RESOURCE_TYPE;
					elem_hint_string = p_hint_string;
				}
			}
		}
	}
	Array out;
	if (elem_type != Variant::NIL) {
		out.set_typed(elem_type, elem_class, Variant());
	}
	for (int i = 0; i < in.size(); i++) {
		Variant item = in[i];
		if (elem_type != Variant::NIL) {
			const String err = _json_to_variant(in[i], elem_type, elem_hint, elem_hint_string, p_depth + 1, item);
			if (!err.is_empty()) {
				return vformat("item %d: %s", i, err);
			}
		}
		out.push_back(item);
	}
	r_value = out;
	return String();
}

static String _json_to_packed(const Variant &p_json, Variant::Type p_type, int p_depth, Variant &r_value) {
	if (p_json.get_type() != Variant::ARRAY) {
		return "expected an array";
	}
	Variant::Type elem_type = Variant::NIL;
	switch (p_type) {
		case Variant::PACKED_BYTE_ARRAY:
		case Variant::PACKED_INT32_ARRAY:
		case Variant::PACKED_INT64_ARRAY:
			elem_type = Variant::INT;
			break;
		case Variant::PACKED_FLOAT32_ARRAY:
		case Variant::PACKED_FLOAT64_ARRAY:
			elem_type = Variant::FLOAT;
			break;
		case Variant::PACKED_STRING_ARRAY:
			elem_type = Variant::STRING;
			break;
		case Variant::PACKED_VECTOR2_ARRAY:
			elem_type = Variant::VECTOR2;
			break;
		case Variant::PACKED_VECTOR3_ARRAY:
			elem_type = Variant::VECTOR3;
			break;
		case Variant::PACKED_VECTOR4_ARRAY:
			elem_type = Variant::VECTOR4;
			break;
		case Variant::PACKED_COLOR_ARRAY:
			elem_type = Variant::COLOR;
			break;
		default:
			return "unsupported array type";
	}
	const Array in = p_json;
	Array converted;
	for (int i = 0; i < in.size(); i++) {
		Variant item;
		const String err = _json_to_variant(in[i], elem_type, PROPERTY_HINT_NONE, String(), p_depth + 1, item);
		if (!err.is_empty()) {
			return vformat("item %d: %s", i, err);
		}
		converted.push_back(item);
	}
	const Variant arg = converted;
	const Variant *args[1] = { &arg };
	Callable::CallError ce;
	Variant::construct(p_type, r_value, args, 1, ce);
	if (ce.error != Callable::CallError::CALL_OK) {
		return "cannot build " + Variant::get_type_name(p_type);
	}
	return String();
}

static String _json_to_basis(const Variant &p_json, Basis &r_basis) {
	if (p_json.get_type() == Variant::ARRAY && Array(p_json).size() == 9) {
		double v[9];
		const String err = _read_components(p_json, "", 9, 9, v);
		if (!err.is_empty()) {
			return err;
		}
		r_basis = Basis(Vector3(v[0], v[1], v[2]), Vector3(v[3], v[4], v[5]), Vector3(v[6], v[7], v[8]));
		return String();
	}
	if (p_json.get_type() != Variant::DICTIONARY) {
		return "expected { \"x\": [..], \"y\": [..], \"z\": [..] }, { \"rotation_degrees\": [..], \"scale\": [..] } or 9 numbers";
	}
	const Dictionary dict = p_json;
	if (dict.has("x") || dict.has("y") || dict.has("z")) {
		Vector3 cols[3] = { Vector3(1, 0, 0), Vector3(0, 1, 0), Vector3(0, 0, 1) };
		const char *keys = "xyz";
		for (int i = 0; i < 3; i++) {
			const String key = String::chr(keys[i]);
			if (dict.has(key)) {
				double v[3] = {};
				const String err = _read_components(dict[key], "xyz", 3, 3, v);
				if (!err.is_empty()) {
					return key + ": " + err;
				}
				cols[i] = Vector3(v[0], v[1], v[2]);
			}
		}
		r_basis = Basis(cols[0], cols[1], cols[2]);
		return String();
	}
	double rot[3] = { 0, 0, 0 };
	double scale[3] = { 1, 1, 1 };
	if (dict.has("rotation_degrees")) {
		const String err = _read_components(dict["rotation_degrees"], "xyz", 3, 3, rot);
		if (!err.is_empty()) {
			return "rotation_degrees: " + err;
		}
	}
	if (dict.has("scale")) {
		const String err = _read_components(dict["scale"], "xyz", 3, 3, scale);
		if (!err.is_empty()) {
			return "scale: " + err;
		}
	}
	r_basis = Basis::from_euler(Vector3(Math::deg_to_rad(rot[0]), Math::deg_to_rad(rot[1]), Math::deg_to_rad(rot[2]))) * Basis::from_scale(Vector3(scale[0], scale[1], scale[2]));
	return String();
}

static String _json_to_variant(const Variant &p_json, Variant::Type p_type, PropertyHint p_hint, const String &p_hint_string, int p_depth, Variant &r_value) {
	if (p_depth > MAX_JSON_DEPTH) {
		return "value is nested too deeply";
	}
	// Exact type already (internal callers, or plain JSON types).
	if (p_json.get_type() == p_type && p_type != Variant::OBJECT && p_type != Variant::ARRAY) {
		r_value = p_json;
		return String();
	}
	if (p_json.get_type() == Variant::STRING && p_type != Variant::STRING && p_type != Variant::OBJECT && _parse_literal(p_json, p_type, r_value)) {
		return String();
	}
	double v[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	String err;
	switch (p_type) {
		case Variant::NIL: {
			r_value = p_json; // Untyped property: keep the JSON value.
		} break;
		case Variant::BOOL: {
			if (_is_number(p_json)) {
				r_value = double(p_json) != 0.0;
			} else if (p_json.get_type() == Variant::STRING && (String(p_json).to_lower() == "true" || String(p_json).to_lower() == "false")) {
				r_value = String(p_json).to_lower() == "true";
			} else {
				return "expected a boolean";
			}
		} break;
		case Variant::INT: {
			if (_is_number(p_json)) {
				const double d = p_json;
				if (!Math::is_equal_approx(d, Math::round(d))) {
					return "expected an integer";
				}
				r_value = int64_t(Math::round(d));
			} else if (p_json.get_type() == Variant::STRING && String(p_json).is_valid_int()) {
				r_value = String(p_json).to_int();
			} else if (p_json.get_type() == Variant::STRING && p_hint == PROPERTY_HINT_ENUM) {
				int64_t value = 0;
				err = _enum_from_name(p_json, p_hint_string, value);
				r_value = value;
			} else if (p_json.get_type() == Variant::ARRAY && p_hint == PROPERTY_HINT_FLAGS) {
				int64_t flags = 0;
				for (const Variant &name : Array(p_json)) {
					int64_t bit = 0;
					err = _flag_from_name(name, p_hint_string, bit);
					if (!err.is_empty()) {
						break;
					}
					flags |= bit;
				}
				r_value = flags;
			} else {
				return p_hint == PROPERTY_HINT_ENUM ? "expected an integer or one of: " + p_hint_string : "expected an integer";
			}
		} break;
		case Variant::FLOAT: {
			if (_is_number(p_json)) {
				r_value = double(p_json);
			} else if (p_json.get_type() == Variant::STRING && String(p_json).is_valid_float()) {
				r_value = String(p_json).to_float();
			} else {
				return "expected a number";
			}
		} break;
		case Variant::STRING: {
			if (p_json.get_type() == Variant::NIL || p_json.get_type() == Variant::ARRAY || p_json.get_type() == Variant::DICTIONARY) {
				return "expected a string";
			}
			r_value = String(p_json);
		} break;
		case Variant::STRING_NAME: {
			if (p_json.get_type() != Variant::STRING) {
				return "expected a string";
			}
			r_value = StringName(String(p_json));
		} break;
		case Variant::NODE_PATH: {
			if (p_json.get_type() != Variant::STRING) {
				return "expected a node path string";
			}
			r_value = NodePath(String(p_json));
		} break;
		case Variant::VECTOR2:
		case Variant::VECTOR2I: {
			err = _read_components(p_json, "xy", 2, 2, v);
			r_value = p_type == Variant::VECTOR2 ? Variant(Vector2(v[0], v[1])) : Variant(Vector2i(v[0], v[1]));
		} break;
		case Variant::VECTOR3:
		case Variant::VECTOR3I: {
			err = _read_components(p_json, "xyz", 3, 3, v);
			r_value = p_type == Variant::VECTOR3 ? Variant(Vector3(v[0], v[1], v[2])) : Variant(Vector3i(v[0], v[1], v[2]));
		} break;
		case Variant::VECTOR4:
		case Variant::VECTOR4I: {
			err = _read_components(p_json, "xyzw", 4, 4, v);
			r_value = p_type == Variant::VECTOR4 ? Variant(Vector4(v[0], v[1], v[2], v[3])) : Variant(Vector4i(v[0], v[1], v[2], v[3]));
		} break;
		case Variant::QUATERNION: {
			err = _read_components(p_json, "xyzw", 4, 4, v);
			r_value = Quaternion(v[0], v[1], v[2], v[3]);
		} break;
		case Variant::PLANE: {
			if (p_json.get_type() == Variant::DICTIONARY && Dictionary(p_json).has("normal")) {
				err = _read_components(Dictionary(p_json)["normal"], "xyz", 3, 3, v);
				v[3] = Dictionary(p_json).get("d", 0.0);
			} else {
				err = _read_components(p_json, "abcd", 4, 4, v);
			}
			r_value = Plane(v[0], v[1], v[2], v[3]);
		} break;
		case Variant::COLOR: {
			v[3] = 1.0;
			if (p_json.get_type() == Variant::STRING) {
				const String s = String(p_json).strip_edges();
				if (Color::html_is_valid(s)) {
					r_value = Color::html(s);
				} else if (Color::find_named_color(s) >= 0) {
					r_value = Color::from_string(s, Color());
				} else {
					return "expected \"#rrggbb[aa]\", a color name, [r, g, b, a] or { r, g, b, a }";
				}
				break;
			}
			err = _read_components(p_json, "rgba", 4, 3, v);
			r_value = Color(v[0], v[1], v[2], v[3]);
		} break;
		case Variant::RECT2:
		case Variant::RECT2I:
		case Variant::AABB: {
			const bool is_aabb = p_type == Variant::AABB;
			const int n = is_aabb ? 3 : 2;
			if (p_json.get_type() == Variant::DICTIONARY && Dictionary(p_json).has("position")) {
				const Dictionary dict = p_json;
				err = _read_components(dict["position"], "xyz", n, n, v);
				if (err.is_empty()) {
					err = _read_components(dict.get("size", Array()), "xyz", n, n, v + n);
				}
			} else if (is_aabb) {
				err = _read_components(p_json, "xyzwhd", 6, 6, v);
			} else {
				err = _read_components(p_json, "xywh", 4, 4, v);
			}
			if (p_type == Variant::RECT2) {
				r_value = Rect2(v[0], v[1], v[2], v[3]);
			} else if (p_type == Variant::RECT2I) {
				r_value = Rect2i(v[0], v[1], v[2], v[3]);
			} else {
				r_value = AABB(Vector3(v[0], v[1], v[2]), Vector3(v[3], v[4], v[5]));
			}
		} break;
		case Variant::TRANSFORM2D: {
			if (p_json.get_type() == Variant::ARRAY) {
				err = _read_components(p_json, "", 6, 6, v);
				r_value = Transform2D(Vector2(v[0], v[1]), Vector2(v[2], v[3]), Vector2(v[4], v[5]));
				break;
			}
			if (p_json.get_type() != Variant::DICTIONARY) {
				return "expected { \"origin\": [x, y], \"rotation_degrees\": r, \"scale\": [x, y] }, { x, y, origin } or 6 numbers";
			}
			const Dictionary dict = p_json;
			double origin[2] = { 0, 0 };
			if (dict.has("origin")) {
				err = _read_components(dict["origin"], "xy", 2, 2, origin);
			}
			if (err.is_empty() && (dict.has("x") || dict.has("y"))) {
				double x[2] = { 1, 0 };
				double y[2] = { 0, 1 };
				if (dict.has("x")) {
					err = _read_components(dict["x"], "xy", 2, 2, x);
				}
				if (err.is_empty() && dict.has("y")) {
					err = _read_components(dict["y"], "xy", 2, 2, y);
				}
				r_value = Transform2D(Vector2(x[0], x[1]), Vector2(y[0], y[1]), Vector2(origin[0], origin[1]));
			} else if (err.is_empty()) {
				double scale[2] = { 1, 1 };
				if (dict.has("scale")) {
					err = _read_components(dict["scale"], "xy", 2, 2, scale);
				}
				double rotation = dict.has("rotation_degrees") ? Math::deg_to_rad(double(dict["rotation_degrees"])) : double(dict.get("rotation", 0.0));
				r_value = Transform2D(rotation, Size2(scale[0], scale[1]), 0, Vector2(origin[0], origin[1]));
			}
		} break;
		case Variant::BASIS: {
			Basis basis;
			err = _json_to_basis(p_json, basis);
			r_value = basis;
		} break;
		case Variant::TRANSFORM3D: {
			if (p_json.get_type() == Variant::ARRAY) {
				err = _read_components(p_json, "", 12, 12, v);
				r_value = Transform3D(Basis(Vector3(v[0], v[1], v[2]), Vector3(v[3], v[4], v[5]), Vector3(v[6], v[7], v[8])), Vector3(v[9], v[10], v[11]));
				break;
			}
			if (p_json.get_type() != Variant::DICTIONARY) {
				return "expected { \"origin\": [x, y, z], \"rotation_degrees\": [x, y, z], \"scale\": [x, y, z] }, { \"basis\": {...}, \"origin\": [...] } or 12 numbers";
			}
			const Dictionary dict = p_json;
			double origin[3] = { 0, 0, 0 };
			if (dict.has("origin")) {
				err = _read_components(dict["origin"], "xyz", 3, 3, origin);
			}
			Basis basis;
			if (err.is_empty()) {
				err = _json_to_basis(dict.has("basis") ? dict["basis"] : Variant(dict), basis);
			}
			r_value = Transform3D(basis, Vector3(origin[0], origin[1], origin[2]));
		} break;
		case Variant::PROJECTION: {
			err = _read_components(p_json, "", 16, 16, v);
			r_value = Projection(Vector4(v[0], v[1], v[2], v[3]), Vector4(v[4], v[5], v[6], v[7]), Vector4(v[8], v[9], v[10], v[11]), Vector4(v[12], v[13], v[14], v[15]));
		} break;
		case Variant::OBJECT: {
			return _json_to_object(p_json, p_hint, p_hint_string, p_depth, r_value);
		}
		case Variant::DICTIONARY: {
			if (p_json.get_type() != Variant::DICTIONARY) {
				return "expected an object";
			}
			r_value = p_json;
		} break;
		case Variant::ARRAY: {
			return _json_to_array(p_json, p_hint, p_hint_string, p_depth, r_value);
		}
		case Variant::PACKED_BYTE_ARRAY:
		case Variant::PACKED_INT32_ARRAY:
		case Variant::PACKED_INT64_ARRAY:
		case Variant::PACKED_FLOAT32_ARRAY:
		case Variant::PACKED_FLOAT64_ARRAY:
		case Variant::PACKED_STRING_ARRAY:
		case Variant::PACKED_VECTOR2_ARRAY:
		case Variant::PACKED_VECTOR3_ARRAY:
		case Variant::PACKED_VECTOR4_ARRAY:
		case Variant::PACKED_COLOR_ARRAY: {
			return _json_to_packed(p_json, p_type, p_depth, r_value);
		}
		default:
			return "properties of type " + Variant::get_type_name(p_type) + " cannot be set from JSON";
	}
	return err;
}

String ai_json_to_variant(const Variant &p_json, Variant::Type p_type, PropertyHint p_hint, const String &p_hint_string, Variant &r_value) {
	return _json_to_variant(p_json, p_type, p_hint, p_hint_string, 0, r_value);
}

bool ai_get_property_info(Object *p_object, const StringName &p_property, PropertyInfo &r_info) {
	ERR_FAIL_NULL_V(p_object, false);
	List<PropertyInfo> props;
	p_object->get_property_list(&props);
	for (const PropertyInfo &pi : props) {
		if (pi.name == p_property && !(pi.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP))) {
			r_info = pi;
			return true;
		}
	}
	return false;
}

String ai_json_to_property(Object *p_object, const StringName &p_property, const Variant &p_json, Variant &r_value) {
	PropertyInfo info;
	if (!ai_get_property_info(p_object, p_property, info)) {
		return "'" + String(p_property) + "' is not a property of " + p_object->get_class();
	}
	if (p_property == CoreStringName(script)) {
		return CODE_REFUSED;
	}
	Variant::Type type = info.type;
	if (type == Variant::NIL && (info.usage & PROPERTY_USAGE_NIL_IS_VARIANT)) {
		// A Variant-typed property: keep the JSON value, but load "res://" strings as resources.
		if (p_json.get_type() == Variant::STRING && String(p_json).begins_with("res://")) {
			type = Variant::OBJECT;
		}
	}
	return _json_to_variant(p_json, type, info.hint, info.hint_string, 0, r_value);
}

static Array _vec_to_json(const double *p_values, int p_count) {
	Array arr;
	for (int i = 0; i < p_count; i++) {
		arr.push_back(_num_or_string(p_values[i]));
	}
	return arr;
}

static Array _v2(const Vector2 &p_v) {
	const double v[2] = { p_v.x, p_v.y };
	return _vec_to_json(v, 2);
}

static Array _v3(const Vector3 &p_v) {
	const double v[3] = { p_v.x, p_v.y, p_v.z };
	return _vec_to_json(v, 3);
}

static Dictionary _basis_to_json(const Basis &p_basis) {
	Dictionary d;
	d["x"] = _v3(p_basis.get_column(0));
	d["y"] = _v3(p_basis.get_column(1));
	d["z"] = _v3(p_basis.get_column(2));
	return d;
}

Variant ai_variant_to_json(const Variant &p_value, int p_depth) {
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::STRING:
			return p_value;
		case Variant::FLOAT:
			return _num_or_string(p_value);
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			return String(p_value);
		case Variant::VECTOR2:
			return _v2(p_value);
		case Variant::VECTOR2I: {
			const Vector2i v = p_value;
			return Array({ v.x, v.y });
		}
		case Variant::VECTOR3:
			return _v3(p_value);
		case Variant::VECTOR3I: {
			const Vector3i v = p_value;
			return Array({ v.x, v.y, v.z });
		}
		case Variant::VECTOR4: {
			const Vector4 v = p_value;
			const double c[4] = { v.x, v.y, v.z, v.w };
			return _vec_to_json(c, 4);
		}
		case Variant::VECTOR4I: {
			const Vector4i v = p_value;
			return Array({ v.x, v.y, v.z, v.w });
		}
		case Variant::QUATERNION: {
			const Quaternion q = p_value;
			const double c[4] = { q.x, q.y, q.z, q.w };
			return _vec_to_json(c, 4);
		}
		case Variant::PLANE: {
			const Plane p = p_value;
			const double c[4] = { p.normal.x, p.normal.y, p.normal.z, p.d };
			return _vec_to_json(c, 4);
		}
		case Variant::COLOR: {
			const Color c = p_value;
			if (c.r < 0 || c.r > 1 || c.g < 0 || c.g > 1 || c.b < 0 || c.b > 1 || c.a < 0 || c.a > 1) {
				const double comps[4] = { c.r, c.g, c.b, c.a };
				return _vec_to_json(comps, 4); // HDR colors do not fit in hex.
			}
			return "#" + c.to_html(true);
		}
		case Variant::RECT2: {
			const Rect2 r = p_value;
			Dictionary d;
			d["position"] = _v2(r.position);
			d["size"] = _v2(r.size);
			return d;
		}
		case Variant::RECT2I: {
			const Rect2i r = p_value;
			Dictionary d;
			d["position"] = Array({ r.position.x, r.position.y });
			d["size"] = Array({ r.size.x, r.size.y });
			return d;
		}
		case Variant::AABB: {
			const AABB b = p_value;
			Dictionary d;
			d["position"] = _v3(b.position);
			d["size"] = _v3(b.size);
			return d;
		}
		case Variant::TRANSFORM2D: {
			const Transform2D t = p_value;
			Dictionary d;
			d["x"] = _v2(t.columns[0]);
			d["y"] = _v2(t.columns[1]);
			d["origin"] = _v2(t.columns[2]);
			return d;
		}
		case Variant::BASIS:
			return _basis_to_json(p_value);
		case Variant::TRANSFORM3D: {
			const Transform3D t = p_value;
			Dictionary d;
			d["basis"] = _basis_to_json(t.basis);
			d["origin"] = _v3(t.origin);
			return d;
		}
		case Variant::PROJECTION: {
			const Projection p = p_value;
			Array arr;
			for (int i = 0; i < 4; i++) {
				for (int j = 0; j < 4; j++) {
					arr.push_back(_num_or_string(p.columns[i][j]));
				}
			}
			return arr;
		}
		case Variant::OBJECT: {
			Object *obj = p_value.get_validated_object();
			if (!obj) {
				return Variant();
			}
			Dictionary d;
			d["type"] = obj->get_class();
			if (Resource *res = Object::cast_to<Resource>(obj)) {
				if (!res->get_path().is_empty() && !res->is_built_in()) {
					d["path"] = res->get_path();
				} else {
					d["built_in"] = true;
				}
			} else if (Node *node = Object::cast_to<Node>(obj)) {
				const String path = AIEditorToolContext::get_node_path(node);
				d["node_path"] = path.is_empty() ? String(node->get_name()) : path;
			}
			return d;
		}
		case Variant::DICTIONARY: {
			const Dictionary in = p_value;
			if (p_depth >= MAX_JSON_DEPTH) {
				return vformat("{...%d entries}", in.size());
			}
			Dictionary out;
			int count = 0;
			for (const KeyValue<Variant, Variant> &E : in) {
				if (count++ >= MAX_JSON_ITEMS) {
					out["..."] = vformat("%d more entries", in.size() - MAX_JSON_ITEMS);
					break;
				}
				out[E.key.get_type() == Variant::STRING ? E.key : Variant(E.key.stringify())] = ai_variant_to_json(E.value, p_depth + 1);
			}
			return out;
		}
		case Variant::PACKED_BYTE_ARRAY: {
			Dictionary d;
			d["type"] = "PackedByteArray";
			d["size"] = PackedByteArray(p_value).size();
			return d;
		}
		default: {
			if (!p_value.is_array()) {
				return p_value.stringify(); // Callable, Signal, RID.
			}
			if (p_depth >= MAX_JSON_DEPTH) {
				return "[...]";
			}
			const Array in = p_value; // Packed arrays convert to Array.
			const int size = in.size();
			Array out;
			for (int i = 0; i < MIN(size, MAX_JSON_ITEMS); i++) {
				out.push_back(ai_variant_to_json(in[i], p_depth + 1));
			}
			if (size > MAX_JSON_ITEMS) {
				out.push_back(vformat("... %d more items", size - MAX_JSON_ITEMS));
			}
			return out;
		}
	}
}
