/**************************************************************************/
/*  view_tools.cpp                                                        */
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

#include "core/crypto/crypto_core.h"
#include "core/io/dir_access.h"
#include "core/io/image.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "editor/editor_interface.h"
#include "editor/run/editor_run.h"
#include "scene/gui/control.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"

static constexpr int DEFAULT_MAX_SIZE = 1024;
static constexpr double EDITOR_SETTLE_SEC = 0.25; // Lets a newly shown main screen draw at least once.
static constexpr double GAME_TIMEOUT_SEC = 5.0;

static AIToolResult _image_result(const Ref<Image> &p_image, int p_max_size, const String &p_label) {
	if (p_image.is_null() || p_image->is_empty()) {
		return AIToolResult::error("Could not capture " + p_label + ": the image is empty.");
	}
	Ref<Image> img = p_image;
	if (img->is_compressed()) {
		img->decompress();
	}
	img->clear_mipmaps();
	img->convert(Image::FORMAT_RGB8);
	const int w = img->get_width();
	const int h = img->get_height();
	if (MAX(w, h) > p_max_size) {
		const double scale = double(p_max_size) / MAX(w, h);
		img->resize(MAX(1, int(w * scale)), MAX(1, int(h * scale)), Image::INTERPOLATE_LANCZOS);
	}
	const Vector<uint8_t> png = img->save_png_to_buffer();
	if (png.is_empty()) {
		return AIToolResult::error("Could not encode the screenshot.");
	}
	Dictionary d;
	d["target"] = p_label;
	d["width"] = img->get_width();
	d["height"] = img->get_height();
	AIToolResult result = AIToolResult::ok(vformat("Screenshot of %s (%dx%d PNG).", p_label, img->get_width(), img->get_height()), d);
	Dictionary image;
	image["media_type"] = "image/png";
	image["data"] = CryptoCore::b64_encode_str(png.ptr(), png.size());
	result.images.push_back(image);
	return result;
}

static void _capture_editor(const String &p_target, int p_max_size, const Callable &p_done) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		p_done.call(AIToolResult::error("The editor closed before the screenshot was taken.").to_dict());
		return;
	}
	Viewport *viewport = nullptr;
	if (p_target == "editor_2d") {
		viewport = ei->get_editor_viewport_2d();
	} else if (p_target == "editor_3d") {
		viewport = ei->get_editor_viewport_3d(0);
	} else {
		viewport = ei->get_base_control()->get_viewport();
	}
	if (!viewport || viewport->get_texture().is_null()) {
		p_done.call(AIToolResult::error("The " + p_target + " viewport is not available.").to_dict());
		return;
	}
	p_done.call(_image_result(viewport->get_texture()->get_image(), p_max_size, p_target).to_dict());
}

static void _on_game_screenshot(int64_t p_width, int64_t p_height, const String &p_path, const Rect2 &p_rect, int p_max_size, const Callable &p_done) {
	const Ref<Image> img = Image::load_from_file(p_path);
	// The running game wrote the file in the OS temp dir for us; do not leave it behind.
	if (p_path.begins_with(OS::get_singleton()->get_temp_path())) {
		DirAccess::remove_absolute(p_path);
	}
	p_done.call(_image_result(img, p_max_size, "game").to_dict());
}

static void _on_game_timeout(const Callable &p_done) {
	// Ignored by the executor when the screenshot already arrived.
	p_done.call(AIToolResult::error("The running game did not answer the screenshot request in time.").to_dict());
}

static void _editor_screenshot(const Dictionary &p_args, const Callable &p_done) {
	const String target = ai_arg_string(p_args, "target", "editor_3d");
	const int max_size = CLAMP(int(ai_arg_int(p_args, "max_size", DEFAULT_MAX_SIZE)), 64, 4096);
	if (target != "editor_2d" && target != "editor_3d" && target != "editor" && target != "game") {
		p_done.call(AIToolResult::error("'target' must be editor_2d, editor_3d, editor or game.").to_dict());
		return;
	}
	if (!AIEditorToolContext::has_editor() || !SceneTree::get_singleton()) {
		p_done.call(AIToolResult::error("Screenshots need the editor.").to_dict());
		return;
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (target == "game") {
		if (!ei->is_playing_scene()) {
			p_done.call(AIToolResult::error("The game is not running. Start it with game_run first.").to_dict());
			return;
		}
		if (!EditorRun::request_screenshot(callable_mp_static(&_on_game_screenshot).bind(max_size, p_done))) {
			p_done.call(AIToolResult::error("Game screenshots need the game embedded in the editor's Game tab (enable 'Embed Game on Next Play' there). A floating game window cannot be captured.").to_dict());
			return;
		}
		SceneTree::get_singleton()->create_timer(GAME_TIMEOUT_SEC)->connect(SNAME("timeout"), callable_mp_static(&_on_game_timeout).bind(p_done), Object::CONNECT_ONE_SHOT);
		return;
	}
	if (target == "editor_2d") {
		ei->set_main_screen_editor("2D");
	} else if (target == "editor_3d") {
		ei->set_main_screen_editor("3D");
	}
	SceneTree::get_singleton()->create_timer(EDITOR_SETTLE_SEC)->connect(SNAME("timeout"), callable_mp_static(&_capture_editor).bind(target, max_size, p_done), Object::CONNECT_ONE_SHOT);
}

void ai_append_view_tools(Vector<Ref<AITool>> &r_tools) {
	Dictionary props;
	props["target"] = ai_enum_prop({ "editor_2d", "editor_3d", "editor", "game" }, "editor_2d / editor_3d: the 2D or 3D viewport (switches to it); editor: the whole editor window; game: the running game (must be embedded in the Game tab).");
	props["max_size"] = ai_prop("integer", "Longest side of the returned image in pixels (default 1024).");
	r_tools.push_back(AIFunctionTool::create("editor_screenshot",
			"Takes a screenshot of an editor viewport or of the running game, returned as a PNG image.",
			AITool::make_schema(props, { "target" }), AIRisk::READ, nullptr, &_editor_screenshot));
}
