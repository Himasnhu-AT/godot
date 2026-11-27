/**************************************************************************/
/*  ai_function_tool.h                                                    */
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

// Owned by W2. Editor tools are plain functions wrapped in AIFunctionTool, so each tool is a schema plus one
// function. Synchronous tools set p_func; tools that need several frames set p_async_func.

#include "../../core/ai_tool.h"

#include "core/io/json.h"

typedef AIToolResult (*AIToolFunc)(const Dictionary &p_args);
// Must eventually call p_done exactly once with AIToolResult::to_dict().
typedef void (*AIToolAsyncFunc)(const Dictionary &p_args, const Callable &p_done);

class AIFunctionTool : public AITool {
	GDCLASS(AIFunctionTool, AITool);

	String name;
	String description;
	Dictionary schema;
	AIRisk risk = AIRisk::READ;
	AIToolFunc func = nullptr;
	AIToolAsyncFunc async_func = nullptr;

public:
	virtual String get_name() const override { return name; }
	virtual String get_description() const override { return description; }
	virtual Dictionary get_input_schema() const override { return schema; }
	virtual AIRisk get_risk() const override { return risk; }
	virtual bool is_undoable() const override { return risk == AIRisk::EDIT_UNDOABLE || risk == AIRisk::DESTRUCTIVE; }
	virtual bool is_async() const override { return async_func != nullptr; }

	virtual AIToolResult execute(const Dictionary &p_args, const AIToolContext &p_context) override {
		ERR_FAIL_NULL_V(func, AIToolResult::error("Tool '" + name + "' has no synchronous implementation."));
		return func(p_args);
	}
	virtual void execute_async(const Dictionary &p_args, const AIToolContext &p_context, const Callable &p_done) override {
		if (async_func) {
			async_func(p_args, p_done);
		} else {
			AITool::execute_async(p_args, p_context, p_done);
		}
	}

	static Ref<AIFunctionTool> create(const String &p_name, const String &p_description, const Dictionary &p_schema, AIRisk p_risk, AIToolFunc p_func, AIToolAsyncFunc p_async_func = nullptr) {
		Ref<AIFunctionTool> tool;
		tool.instantiate();
		tool->name = p_name;
		tool->description = p_description;
		tool->schema = p_schema;
		tool->risk = p_risk;
		tool->func = p_func;
		tool->async_func = p_async_func;
		return tool;
	}
};

// Schema helpers.
inline Dictionary ai_prop(const String &p_type, const String &p_description) {
	return AITool::make_property(p_type, p_description);
}

inline Dictionary ai_array_prop(const String &p_item_type, const String &p_description) {
	Dictionary prop = AITool::make_property("array", p_description);
	Dictionary items;
	items["type"] = p_item_type;
	prop["items"] = items;
	return prop;
}

inline Dictionary ai_enum_prop(const PackedStringArray &p_values, const String &p_description) {
	Dictionary prop = AITool::make_property("string", p_description);
	Array values;
	for (const String &v : p_values) {
		values.push_back(v);
	}
	prop["enum"] = values;
	return prop;
}

// An object whose values may be any JSON value (property maps).
inline Dictionary ai_object_prop(const String &p_description) {
	Dictionary prop = AITool::make_property("object", p_description);
	prop["additionalProperties"] = true;
	return prop;
}

// Argument helpers. JSON numbers may arrive as floats.
inline String ai_arg_string(const Dictionary &p_args, const String &p_key, const String &p_default = String()) {
	const Variant v = p_args.get(p_key, Variant());
	return v.get_type() == Variant::NIL ? p_default : String(v);
}

inline int64_t ai_arg_int(const Dictionary &p_args, const String &p_key, int64_t p_default) {
	const Variant v = p_args.get(p_key, Variant());
	if (v.get_type() == Variant::INT || v.get_type() == Variant::FLOAT) {
		return int64_t(double(v));
	}
	if (v.get_type() == Variant::STRING && String(v).is_valid_int()) {
		return String(v).to_int();
	}
	return p_default;
}

inline bool ai_arg_bool(const Dictionary &p_args, const String &p_key, bool p_default) {
	const Variant v = p_args.get(p_key, Variant());
	return v.get_type() == Variant::NIL ? p_default : bool(v);
}

// Strings from a JSON array argument (a single string is accepted as a one-item list).
inline Vector<String> ai_arg_string_list(const Dictionary &p_args, const String &p_key) {
	Vector<String> ret;
	const Variant v = p_args.get(p_key, Variant());
	if (v.get_type() == Variant::STRING) {
		ret.push_back(v);
	} else if (v.get_type() == Variant::ARRAY || v.get_type() == Variant::PACKED_STRING_ARRAY) {
		const Array arr = v;
		for (const Variant &item : arr) {
			ret.push_back(item);
		}
	}
	return ret;
}

// A result whose text is a one-line summary followed by the structured data as compact JSON.
inline AIToolResult ai_ok_with_json(const String &p_summary, const Dictionary &p_structured) {
	return AIToolResult::ok(p_summary + "\n" + JSON::stringify(p_structured, "", false), p_structured);
}

void ai_append_scene_tools(Vector<Ref<AITool>> &r_tools);
void ai_append_node_tools(Vector<Ref<AITool>> &r_tools);
void ai_append_fs_tools(Vector<Ref<AITool>> &r_tools);
void ai_append_script_tools(Vector<Ref<AITool>> &r_tools);
void ai_append_run_tools(Vector<Ref<AITool>> &r_tools);
void ai_append_view_tools(Vector<Ref<AITool>> &r_tools);
