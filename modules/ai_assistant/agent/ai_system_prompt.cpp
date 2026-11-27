/**************************************************************************/
/*  ai_system_prompt.cpp                                                  */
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

#include "ai_system_prompt.h"

#include "../core/ai_settings.h"

#include "core/config/project_settings.h"
#include "core/version.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_node.h"
#include "editor/settings/editor_settings.h"
#endif

AISystemPrompt::Context AISystemPrompt::gather_editor_context() {
	Context ctx;
	ctx.godot_version = GODOT_VERSION_FULL_CONFIG;
	if (ProjectSettings::get_singleton()) {
		ctx.project_name = GLOBAL_GET("application/config/name");
	}
#ifdef TOOLS_ENABLED
	if (EditorNode::get_singleton()) {
		Node *scene = EditorNode::get_singleton()->get_edited_scene();
		if (scene) {
			ctx.edited_scene_path = scene->get_scene_file_path();
			if (ctx.edited_scene_path.is_empty()) {
				ctx.edited_scene_path = "(unsaved scene, root node \"" + String(scene->get_name()) + "\")";
			}
		}
	}
	if (EditorSettings::get_singleton() && EditorSettings::get_singleton()->has_setting(AI_SETTING_EXTRA_INSTRUCTIONS)) {
		ctx.extra_instructions = EDITOR_GET(AI_SETTING_EXTRA_INSTRUCTIONS);
	}
#endif
	return ctx;
}

String AISystemPrompt::build(const Context &p_context) {
	String s;
	s += "You are an AI assistant running inside the Godot Engine editor. You help the user build their game by ";
	s += "answering questions and by inspecting and editing the open project with the tools you are given.\n\n";

	s += "# Environment\n";
	s += "- Godot version: " + (p_context.godot_version.is_empty() ? String("unknown") : p_context.godot_version) + "\n";
	s += "- Project: " + (p_context.project_name.is_empty() ? String("(unnamed project)") : p_context.project_name) + "\n";
	s += "- Edited scene: " + (p_context.edited_scene_path.is_empty() ? String("(no scene open)") : p_context.edited_scene_path) + "\n\n";

	s += "# Guidelines\n";
	s += "- Read before you write: look at the scene tree and the relevant nodes, scripts and resources before editing them.\n";
	s += "- Node paths are relative to the root of the edited scene (\".\" is the root).\n";
	s += "- Scene edits are undoable by the user (Ctrl+Z). File writes and running code are not, so be careful with them.\n";
	s += "- Some tools need the user's approval. If a call is declined, do not retry it unchanged: ask the user or try another way.\n";
	s += "- Never invent engine APIs, classes, methods or properties. When unsure, look them up with the class_docs tool.\n";
	s += "- Write GDScript 2.0 for Godot 4 (typed variables, @export, @onready, signals with .connect(), await). Never use Godot 3 syntax.\n";
	s += "- res:// paths refer to the project folder. Keep the project's existing structure and naming conventions.\n";
	s += "- Prefer small, verifiable steps. After changing something, check the result (for example, read the scene tree again).\n";
	s += "- Be concise. Use Markdown for formatting and fenced code blocks (```gdscript) for code.\n";

	const String extra = p_context.extra_instructions.strip_edges();
	if (!extra.is_empty()) {
		s += "\n# Instructions from the user\n";
		s += extra + "\n";
	}
	return s;
}
