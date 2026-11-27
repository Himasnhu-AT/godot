/**************************************************************************/
/*  ai_tool.cpp                                                           */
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

#include "ai_tool.h"

Dictionary AITool::get_input_schema() const {
	return make_schema(Dictionary());
}

AIToolResult AITool::execute(const Dictionary &p_args, const AIToolContext &p_context) {
	return AIToolResult::error("Tool '" + get_name() + "' does not implement execute().");
}

void AITool::execute_async(const Dictionary &p_args, const AIToolContext &p_context, const Callable &p_done) {
	const AIToolResult result = execute(p_args, p_context);
	p_done.call(result.to_dict());
}

AIToolSpec AITool::get_spec() const {
	AIToolSpec spec;
	spec.name = get_name();
	spec.description = get_description();
	spec.input_schema = get_input_schema();
	return spec;
}

Dictionary AITool::make_schema(const Dictionary &p_properties, const PackedStringArray &p_required) {
	Dictionary schema;
	schema["type"] = "object";
	schema["properties"] = p_properties;
	if (!p_required.is_empty()) {
		Array req;
		for (const String &r : p_required) {
			req.push_back(r);
		}
		schema["required"] = req;
	}
	return schema;
}

Dictionary AITool::make_property(const String &p_type, const String &p_description) {
	Dictionary prop;
	prop["type"] = p_type;
	prop["description"] = p_description;
	return prop;
}
