/**************************************************************************/
/*  script_tools.cpp                                                      */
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

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/class_db.h"
#include "core/object/editor_language.h"
#include "core/object/script_language.h"
#include "editor/doc/doc_tools.h"
#include "editor/doc/editor_help.h"

static constexpr int MAX_DOC_ITEMS = 120;
static constexpr int MAX_SOURCE_BYTES = 1024 * 1024;

static ScriptLanguage *_find_language(const String &p_name_or_extension) {
	const String wanted = p_name_or_extension.to_lower();
	for (int i = 0; i < ScriptServer::get_language_count(); i++) {
		ScriptLanguage *lang = ScriptServer::get_language(i);
		if (lang->get_name().to_lower() == wanted || lang->get_extension().to_lower() == wanted) {
			return lang;
		}
	}
	return nullptr;
}

// script_validate

static AIToolResult _validate_source(ScriptLanguage *p_lang, const String &p_source, const String &p_path) {
	List<EditorLanguage::ScriptError> errors;
	List<EditorLanguage::Warning> warnings;
	const bool valid = p_lang->get_editor_language()->validate(p_source, p_path, &errors, &warnings, nullptr, nullptr);
	Array err_arr;
	Array warn_arr;
	String text;
	for (const EditorLanguage::ScriptError &e : errors) {
		Dictionary d;
		d["line"] = e.start_line;
		d["column"] = e.start_column;
		d["message"] = e.message;
		if (!e.path.is_empty() && e.path != p_path) {
			d["path"] = e.path;
		}
		err_arr.push_back(d);
		text += vformat("ERROR %d:%d %s\n", e.start_line, e.start_column, e.message);
	}
	for (const EditorLanguage::Warning &w : warnings) {
		Dictionary d;
		d["line"] = w.start_line;
		d["column"] = w.start_column;
		d["code"] = w.string_code;
		d["message"] = w.message;
		warn_arr.push_back(d);
		text += vformat("WARNING %d:%d (%s) %s\n", w.start_line, w.start_column, w.string_code, w.message);
	}
	Dictionary d;
	d["valid"] = valid && errors.is_empty();
	d["language"] = p_lang->get_name();
	d["errors"] = err_arr;
	d["warnings"] = warn_arr;
	const String where = p_path.is_empty() ? String("The script") : p_path;
	String summary = bool(d["valid"]) ? vformat("%s is valid (%d warnings).", where, warn_arr.size()) : vformat("%s has %d errors and %d warnings.", where, err_arr.size(), warn_arr.size());
	return AIToolResult::ok(summary + (text.is_empty() ? String() : "\n" + text), d);
}

static AIToolResult _script_validate(const Dictionary &p_args) {
	const String raw_path = ai_arg_string(p_args, "path");
	if (!raw_path.is_empty()) {
		String path;
		const String err = AIEditorToolContext::validate_res_path(raw_path, path);
		if (!err.is_empty()) {
			return AIToolResult::error(err);
		}
		ScriptLanguage *lang = ScriptServer::get_language_for_extension(path.get_extension());
		if (!lang) {
			return AIToolResult::error("No script language handles ." + path.get_extension() + " files.");
		}
		if (!FileAccess::exists(path)) {
			return AIToolResult::error("File not found: '" + path + "'.");
		}
		return _validate_source(lang, FileAccess::get_file_as_string(path), path);
	}
	if (!p_args.has("source")) {
		return AIToolResult::error("Pass either 'path' or 'source'.");
	}
	ScriptLanguage *lang = _find_language(ai_arg_string(p_args, "language", "gd"));
	if (!lang) {
		return AIToolResult::error("Unknown script language '" + ai_arg_string(p_args, "language") + "'.");
	}
	return _validate_source(lang, ai_arg_string(p_args, "source"), String());
}

// script_create

static AIToolResult _script_create(const Dictionary &p_args) {
	String path;
	const String err = AIEditorToolContext::validate_res_path(ai_arg_string(p_args, "path"), path);
	if (!err.is_empty()) {
		return AIToolResult::error(err);
	}
	ScriptLanguage *lang = ScriptServer::get_language_for_extension(path.get_extension());
	if (!lang) {
		return AIToolResult::error("No script language handles ." + path.get_extension() + " files.");
	}
	if (FileAccess::exists(path)) {
		return AIToolResult::error("'" + path + "' already exists. Use fs_write_file to change it.");
	}
	const String base_type = ai_arg_string(p_args, "base_type", "Node");
	if (!ClassDB::class_exists(base_type) && !ScriptServer::is_global_class(base_type)) {
		return AIToolResult::error("Unknown base type '" + base_type + "'.");
	}
	String content = ai_arg_string(p_args, "content");
	if (content.is_empty()) {
		if (lang->get_extension() != "gd") {
			return AIToolResult::error("Pass 'content' for " + lang->get_name() + " scripts.");
		}
		content = "extends " + base_type + "\n\n\nfunc _ready() -> void:\n\tpass\n";
	}
	if (content.utf8().length() > MAX_SOURCE_BYTES) {
		return AIToolResult::error("The script is too large.");
	}
	const String dir = path.get_base_dir();
	if (!DirAccess::exists(dir)) {
		DirAccess::make_dir_recursive_absolute(ProjectSettings::get_singleton()->globalize_path(dir));
	}
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
	if (f.is_null()) {
		return AIToolResult::error("Cannot write '" + path + "'.");
	}
	f->store_string(content);
	f.unref();
	AIEditorToolContext::notify_file_changed(path);

	AIToolResult validation = _validate_source(lang, content, path);
	AIToolResult result = AIToolResult::ok("Created " + path + ". " + validation.text, validation.structured);
	result.structured["path"] = path;
	return result;
}

// class_docs

static String _method_signature(const DocData::MethodDoc &p_method) {
	Vector<String> args;
	for (const DocData::ArgumentDoc &a : p_method.arguments) {
		String arg = a.name + ": " + a.type;
		if (!a.default_value.is_empty()) {
			arg += " = " + a.default_value;
		}
		args.push_back(arg);
	}
	String sig = p_method.name + "(" + String(", ").join(args) + ")";
	if (!p_method.return_type.is_empty()) {
		sig += " -> " + p_method.return_type;
	}
	if (!p_method.qualifiers.is_empty()) {
		sig += " " + p_method.qualifiers;
	}
	return sig;
}

static String _method_signature(const MethodInfo &p_method) {
	Vector<String> args;
	for (const PropertyInfo &a : p_method.arguments) {
		args.push_back(a.name + ": " + (a.class_name != StringName() ? String(a.class_name) : Variant::get_type_name(a.type)));
	}
	String sig = String(p_method.name) + "(" + String(", ").join(args) + ")";
	if (p_method.return_val.type != Variant::NIL || p_method.return_val.class_name != StringName()) {
		sig += " -> " + (p_method.return_val.class_name != StringName() ? String(p_method.return_val.class_name) : Variant::get_type_name(p_method.return_val.type));
	}
	return sig;
}

static AIToolResult _docs_from_doc_data(const DocData::ClassDoc &p_doc, const String &p_member) {
	Dictionary d;
	d["class_name"] = p_doc.name;
	d["inherits"] = p_doc.inherits;
	if (!p_member.is_empty()) {
		for (const DocData::PropertyDoc &p : p_doc.properties) {
			if (p.name == p_member) {
				d["kind"] = "property";
				d["type"] = p.type;
				d["default"] = p.default_value;
				d["description"] = p.description.strip_edges();
				return ai_ok_with_json(vformat("%s.%s: %s = %s\n%s", p_doc.name, p.name, p.type, p.default_value, p.description.strip_edges()), d);
			}
		}
		for (int kind = 0; kind < 2; kind++) {
			const Vector<DocData::MethodDoc> &list = kind == 0 ? p_doc.methods : p_doc.signals;
			for (const DocData::MethodDoc &m : list) {
				if (m.name == p_member) {
					d["kind"] = kind == 0 ? "method" : "signal";
					d["signature"] = _method_signature(m);
					d["description"] = m.description.strip_edges();
					return ai_ok_with_json(vformat("%s %s.%s\n%s", kind == 0 ? "method" : "signal", p_doc.name, _method_signature(m), m.description.strip_edges()), d);
				}
			}
		}
		for (const DocData::ConstantDoc &c : p_doc.constants) {
			if (c.name == p_member) {
				d["kind"] = "constant";
				d["value"] = c.value;
				d["enum"] = c.enumeration;
				d["description"] = c.description.strip_edges();
				return ai_ok_with_json(vformat("%s.%s = %s\n%s", p_doc.name, c.name, c.value, c.description.strip_edges()), d);
			}
		}
		return AIToolResult::error("'" + p_member + "' is not documented in " + p_doc.name + " (inherited members are documented in the parent class '" + p_doc.inherits + "').");
	}
	String text = "class " + p_doc.name + (p_doc.inherits.is_empty() ? String() : " extends " + p_doc.inherits) + "\n" + p_doc.brief_description.strip_edges() + "\n";
	Array props;
	text += "\nProperties:\n";
	for (int i = 0; i < MIN(p_doc.properties.size(), MAX_DOC_ITEMS); i++) {
		const DocData::PropertyDoc &p = p_doc.properties[i];
		props.push_back(p.name);
		text += "  " + p.name + ": " + p.type + (p.default_value.is_empty() ? String() : " = " + p.default_value) + "\n";
	}
	Array methods;
	text += "Methods:\n";
	for (int i = 0; i < MIN(p_doc.methods.size(), MAX_DOC_ITEMS); i++) {
		methods.push_back(p_doc.methods[i].name);
		text += "  " + _method_signature(p_doc.methods[i]) + "\n";
	}
	Array signals;
	text += "Signals:\n";
	for (const DocData::MethodDoc &s : p_doc.signals) {
		signals.push_back(s.name);
		text += "  " + _method_signature(s) + "\n";
	}
	d["brief_description"] = p_doc.brief_description.strip_edges();
	d["properties"] = props;
	d["methods"] = methods;
	d["signals"] = signals;
	text += "Inherited members are documented in the parent classes. Pass 'member' for the full description of one member.";
	return AIToolResult::ok(text, d);
}

static AIToolResult _docs_from_class_db(const StringName &p_class, const String &p_member) {
	Dictionary d;
	d["class_name"] = p_class;
	d["inherits"] = ClassDB::get_parent_class(p_class);
	List<PropertyInfo> plist;
	ClassDB::get_property_list(p_class, &plist, p_member.is_empty());
	List<MethodInfo> mlist;
	ClassDB::get_method_list(p_class, &mlist, p_member.is_empty());
	List<MethodInfo> slist;
	ClassDB::get_signal_list(p_class, &slist, p_member.is_empty());
	if (!p_member.is_empty()) {
		for (const PropertyInfo &p : plist) {
			if (p.name == p_member) {
				d["kind"] = "property";
				d["type"] = Variant::get_type_name(p.type);
				return ai_ok_with_json(vformat("%s.%s: %s", p_class, p.name, Variant::get_type_name(p.type)), d);
			}
		}
		for (const MethodInfo &m : mlist) {
			if (m.name == p_member) {
				d["kind"] = "method";
				d["signature"] = _method_signature(m);
				return ai_ok_with_json("method " + String(p_class) + "." + _method_signature(m), d);
			}
		}
		for (const MethodInfo &s : slist) {
			if (s.name == p_member) {
				d["kind"] = "signal";
				d["signature"] = _method_signature(s);
				return ai_ok_with_json("signal " + String(p_class) + "." + _method_signature(s), d);
			}
		}
		return AIToolResult::error("'" + p_member + "' is not a member of " + String(p_class) + ".");
	}
	String text = "class " + String(p_class) + " extends " + String(ClassDB::get_parent_class(p_class)) + "\n(No documentation loaded; listing from ClassDB.)\nProperties:\n";
	Array props;
	for (const PropertyInfo &p : plist) {
		if ((p.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP)) || props.size() >= MAX_DOC_ITEMS) {
			continue;
		}
		props.push_back(p.name);
		text += "  " + p.name + ": " + Variant::get_type_name(p.type) + "\n";
	}
	Array methods;
	text += "Methods:\n";
	for (const MethodInfo &m : mlist) {
		if (String(m.name).begins_with("_") || methods.size() >= MAX_DOC_ITEMS) {
			continue;
		}
		methods.push_back(m.name);
		text += "  " + _method_signature(m) + "\n";
	}
	Array signals;
	text += "Signals:\n";
	for (const MethodInfo &s : slist) {
		signals.push_back(s.name);
		text += "  " + _method_signature(s) + "\n";
	}
	d["properties"] = props;
	d["methods"] = methods;
	d["signals"] = signals;
	return AIToolResult::ok(text, d);
}

static AIToolResult _class_docs(const Dictionary &p_args) {
	const String class_name = ai_arg_string(p_args, "class_name").strip_edges();
	const String member = ai_arg_string(p_args, "member").strip_edges();
	if (AIEditorToolContext::has_editor()) {
		DocTools *doc = EditorHelp::get_doc_data();
		const DocData::ClassDoc *cd = doc ? doc->class_list.getptr(class_name) : nullptr;
		if (cd) {
			return _docs_from_doc_data(*cd, member);
		}
	}
	if (ClassDB::class_exists(class_name)) {
		return _docs_from_class_db(class_name, member);
	}
	return AIToolResult::error("Unknown class '" + class_name + "'. Class names are case-sensitive, e.g. CharacterBody3D.");
}

void ai_append_script_tools(Vector<Ref<AITool>> &r_tools) {
	{
		Dictionary props;
		props["path"] = ai_prop("string", "res:// path of a script to check.");
		props["source"] = ai_prop("string", "Script source to check instead of a file.");
		props["language"] = ai_prop("string", "Language of 'source' (name or extension, default gd).");
		r_tools.push_back(AIFunctionTool::create("script_validate", "Checks a script for errors and warnings without running it. Pass 'path' or 'source'.",
				AITool::make_schema(props), AIRisk::READ, &_script_validate));
	}
	{
		Dictionary props;
		props["path"] = ai_prop("string", "res:// path of the new script, e.g. res://player.gd.");
		props["content"] = ai_prop("string", "Source code. Default: a minimal script extending base_type.");
		props["base_type"] = ai_prop("string", "Class the default script extends (default Node).");
		r_tools.push_back(AIFunctionTool::create("script_create", "Creates a new script file and reports its errors. Attach it with node_set_properties {\"script\": \"res://...\"}.",
				AITool::make_schema(props, { "path" }), AIRisk::WRITE_FS, &_script_create));
	}
	{
		Dictionary props;
		props["class_name"] = ai_prop("string", "Engine class, e.g. CharacterBody3D.");
		props["member"] = ai_prop("string", "Optional property, method, signal or constant to describe in full.");
		r_tools.push_back(AIFunctionTool::create("class_docs", "Looks up the built-in documentation of an engine class or one of its members.",
				AITool::make_schema(props, { "class_name" }), AIRisk::READ, &_class_docs));
	}
}
