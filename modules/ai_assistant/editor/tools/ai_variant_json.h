/**************************************************************************/
/*  ai_variant_json.h                                                     */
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

// Owned by W2. Conversion between JSON values (as parsed into Variants: numbers, strings, bools, null, arrays,
// dictionaries) and engine Variants, driven by the type of the target property.

#include "core/object/object.h"
#include "core/variant/variant.h"

// Converts p_json to a value of p_type. p_hint/p_hint_string refine the conversion (enum names, resource
// classes, typed arrays). Returns an empty string on success, otherwise a message for the model.
String ai_json_to_variant(const Variant &p_json, Variant::Type p_type, PropertyHint p_hint, const String &p_hint_string, Variant &r_value);

// Converts p_json for the property p_property of p_object. Fails when the property does not exist.
String ai_json_to_property(Object *p_object, const StringName &p_property, const Variant &p_json, Variant &r_value);

// Whether instances of p_class carry code that runs in the editor or the game (Script and its subclasses, such as
// GDScript, CSharpScript and ScriptExtension, and GDExtension). Values of such classes are never accepted from JSON:
// scripts are attached only with the node_attach_script tool, which asks for approval.
bool ai_is_code_class(const StringName &p_class);

// Finds a property in the object's property list (editor-visible or not).
bool ai_get_property_info(Object *p_object, const StringName &p_property, PropertyInfo &r_info);

// Converts a Variant to a JSON-friendly value for reporting. Vectors become arrays, colors "#rrggbbaa",
// resources { "type", "path" }, nodes { "type", "node_path" }. Large containers are truncated.
Variant ai_variant_to_json(const Variant &p_value, int p_depth = 0);
