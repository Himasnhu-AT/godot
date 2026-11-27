/**************************************************************************/
/*  ai_runtime_variant.h                                                  */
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

// Runtime-safe conversion between JSON values (numbers, strings, bools, null, arrays, dictionaries) and engine
// Variants, used by the game bridge inside the running game. Unlike editor/tools/ai_variant_json, it has no editor
// dependency, and it resolves node paths against the running SceneTree instead of the edited scene.

#include "core/object/object.h"
#include "core/variant/variant.h"

// A JSON-friendly copy of p_value for reports. Vectors become arrays of numbers, colors "#rrggbbaa", transforms
// { origin, rotation_degrees, scale }, nodes { type, path }, resources { type, path }. Large containers are cut.
Variant ai_runtime_to_json(const Variant &p_value, int p_depth = 0);

// Converts p_json to a value of p_type (NIL: any value is kept as is). p_hint/p_hint_string refine the conversion
// (enum names, resource classes). Returns an empty string on success, otherwise a message for the model.
String ai_runtime_from_json(const Variant &p_json, Variant::Type p_type, PropertyHint p_hint, const String &p_hint_string, Variant &r_value);

// Converts p_json for the property p_property of p_object. p_property may be an indexed path such as
// "position:x". Fails when the property does not exist.
String ai_runtime_json_to_property(Object *p_object, const String &p_property, const Variant &p_json, Variant &r_value);
