# Base class for --ai-verify probes (compatible with Summer Engine's --summer-verify probes).
#
# The engine runs the project's main scene as a normal game, in a window parked off-screen that never takes focus or
# captures the mouse, and adds the probe as /root/SummerProbe before the main scene. Before the probe enters the tree
# it sets:
#   summer_out_dir / ai_out_dir         : String - absolute folder for results.json and frames
#   summer_max_seconds / ai_max_seconds : int    - time budget; the probe auto-finishes (finished: false) when it runs out
#
# <out>/results.json:
#   { "reports": {..}, "frames": [names], "errors_seen": [lines], "frame_warnings": [strings],
#     "duration_ms": int, "finished": bool }
# Each errors_seen line is LEVEL|file:line|function|code|rationale, written by the engine to <out>/errors.log.
#
# Usage: extend this file (by path, or copy it into your project) and write the test in _ready():
#   extends "res://tests/ai_verify/probe_base.gd"
#   func _ready() -> void:
#       super._ready()
#       await settle()
#       save_frame("start")
#       report("player", str(player_position()))
#       finish()
#
# Notes from running it:
#   * Await settle() before the first save_frame(): the main scene is only drawn a frame or two after _ready().
#   * Under --headless there is no renderer, so frames can't be captured; --ai-verify never runs headless.
#   * The real mouse is never captured. A game that asks for MOUSE_MODE_CAPTURED gets MOUSE_MODE_VISIBLE, so code that
#     only reads mouse motion while captured ignores look(); drive the camera with its input actions instead.
#   * Hold durations are wall-clock: assert inequalities, not exact positions.
extends Node

var summer_out_dir: String = ""
var summer_max_seconds: int = 20
var ai_out_dir: String = ""
var ai_max_seconds: int = 0

var _reports: Dictionary = {}
var _frames: Array = []
var _frame_warnings: Array = []
var _start_ms: int = 0
var _finished: bool = false


func _enter_tree() -> void:
	_start_ms = Time.get_ticks_msec()


func _ready() -> void:
	# Auto-finish when the budget runs out, so a stuck probe still leaves its partial results. The engine also ends
	# the run 10 s later in case this timer never fires (a paused tree, a probe that skips super._ready()).
	process_mode = Node.PROCESS_MODE_ALWAYS
	var t := Timer.new()
	t.one_shot = true
	t.process_mode = Node.PROCESS_MODE_ALWAYS
	t.wait_time = float(max_seconds())
	t.timeout.connect(_on_deadline)
	add_child(t)
	t.start()


func _on_deadline() -> void:
	if not _finished:
		report("_timeout", true)
		_finish(false)


func out_dir() -> String:
	return ai_out_dir if ai_out_dir != "" else summer_out_dir


func max_seconds() -> int:
	return ai_max_seconds if ai_max_seconds > 0 else summer_max_seconds


# --- Reporting -------------------------------------------------------------------------------------------------------

func report(key: String, value) -> void:
	_reports[key] = value


func dump_tree(max_depth: int = 6) -> void:
	# Names and classes of the live scene tree, under reports.tree.
	var lines: Array = []
	_dump_node(get_tree().root, 0, max_depth, lines)
	report("tree", lines)


func _dump_node(n: Node, depth: int, max_depth: int, lines: Array) -> void:
	if depth > max_depth:
		return
	lines.append("%s%s (%s)" % ["  ".repeat(depth), n.name, n.get_class()])
	for c in n.get_children():
		_dump_node(c, depth + 1, max_depth, lines)


func report_runtime() -> void:
	# Where the window is and what the mouse does, to check the run stayed off-screen and never grabbed the cursor.
	report("_window_position", str(DisplayServer.window_get_position()))
	report("_window_mode", DisplayServer.window_get_mode())
	report("_window_focused", get_window().has_focus())
	report("_mouse_mode_effective", DisplayServer.mouse_get_mode())
	report("_mouse_mode_input", Input.mouse_mode)
	report("_user_data_dir", OS.get_user_data_dir())
	report("_renderer", has_renderer())


# --- Waiting ---------------------------------------------------------------------------------------------------------

func has_renderer() -> bool:
	# DisplayServer's name is the honest signal; OS.has_feature("headless") isn't.
	return DisplayServer.get_name() != "headless"


func settle(frames: int = 1) -> void:
	# Wait until the renderer has presented `frames` more frames (process frames under --headless). Bounded.
	if not has_renderer():
		for _i in range(maxi(1, frames) + 1):
			await get_tree().process_frame
		return
	var target := Engine.get_frames_drawn() + maxi(1, frames)
	var guard := 0
	while Engine.get_frames_drawn() < target and guard < 600:
		guard += 1
		await get_tree().process_frame
	if guard >= 600:
		report("_settle_timeout", true)


func settle_physics(frames: int = 1) -> void:
	# Physics bodies added this frame have no space yet; wait one physics frame (two for raycasts and contacts).
	for _i in range(maxi(1, frames)):
		await get_tree().physics_frame


func settle_navigation(max_frames: int = 60) -> bool:
	# map_get_path() returns [] without an error until the map has synchronized twice. Returns false on timeout.
	var map := get_viewport().world_3d.navigation_map
	for _i in range(maxi(1, max_frames)):
		if NavigationServer3D.map_get_iteration_id(map) >= 2:
			return true
		await get_tree().physics_frame
	report("_navigation_settle_timeout", true)
	return false


func wait_seconds(seconds: float) -> void:
	# Wall-clock wait that keeps running while the game is paused.
	await get_tree().create_timer(seconds, true).timeout


func wait_frames(frames: int) -> void:
	# Deterministic wait in physics frames.
	for _i in range(maxi(1, frames)):
		await get_tree().physics_frame


# --- Looking ---------------------------------------------------------------------------------------------------------

func save_frame(name: String) -> String:
	# Save the current frame to <out>/<name>.jpg and return its path ("" on failure).
	if not has_renderer():
		_warn_frame("save_frame(\"%s\") under --headless: there is no renderer, so no frame can be captured." % name)
	elif Engine.get_frames_drawn() < 1:
		_warn_frame("save_frame(\"%s\") ran before any frame was presented, so the image is only the clear colour. `await settle()` first." % name)
	var vp := get_viewport()
	if vp == null or vp.get_texture() == null:
		return ""
	var img := vp.get_texture().get_image()
	if img == null:
		return ""
	var fname := name if name.ends_with(".jpg") else name + ".jpg"
	var path := out_dir().path_join(fname)
	if img.save_jpg(path, 0.75) != OK:
		return ""
	if not _frames.has(fname):
		_frames.append(fname)
	return path


func _warn_frame(warning: String) -> void:
	if not _frame_warnings.has(warning):
		_frame_warnings.append(warning)


func node(path: String) -> Node:
	# A node by path: absolute ("/root/Main/Player"), or relative to the current scene ("Player/Camera").
	if path.begins_with("/"):
		return get_tree().root.get_node_or_null(NodePath(path))
	var scene := get_tree().current_scene
	return scene.get_node_or_null(NodePath(path)) if scene else null


func find_player() -> Node:
	# The node in group "player", else the first CharacterBody3D/2D, else a Node2D/3D whose name contains "player".
	var grouped := get_tree().get_first_node_in_group("player")
	if grouped != null:
		return grouped
	var scene := get_tree().current_scene
	if scene == null:
		return null
	var found := _find_first(scene, func(n: Node) -> bool: return n is CharacterBody3D or n is CharacterBody2D)
	if found == null:
		found = _find_first(scene, func(n: Node) -> bool: return (n is Node3D or n is Node2D) and n.name.to_lower().contains("player"))
	return found


func player_position() -> Variant:
	# Global position of find_player() (Vector3 or Vector2), or null without a player.
	var p := find_player()
	if p is Node3D or p is Node2D:
		return p.global_position
	return null


func _find_first(root: Node, pred: Callable) -> Node:
	for c in root.get_children():
		if pred.call(c):
			return c
		var deeper := _find_first(c, pred)
		if deeper != null:
			return deeper
	return null


# --- Acting ----------------------------------------------------------------------------------------------------------

func press(action: String, hold_ms: int = 100) -> void:
	# Press an input action, hold it for hold_ms and release it.
	await hold(action, hold_ms)


func hold(action: String, ms: int) -> void:
	# Hold an input action down for `ms` milliseconds (wall clock), then release it.
	_set_action(action, true)
	await get_tree().create_timer(ms / 1000.0, true).timeout
	_set_action(action, false)


func hold_frames(action: String, frames: int) -> void:
	# Hold an input action for a number of physics frames: repeatable, unlike hold().
	_set_action(action, true)
	await wait_frames(frames)
	_set_action(action, false)


func _set_action(action: String, pressed: bool) -> void:
	if not InputMap.has_action(action):
		report("_unknown_action_" + action, true)
		return
	var ev := InputEventAction.new()
	ev.action = action
	ev.pressed = pressed
	ev.strength = 1.0 if pressed else 0.0
	Input.parse_input_event(ev)


func key(keycode: int, hold_ms: int = 100) -> void:
	# Press and release a key by keycode (e.g. KEY_SPACE).
	var ev := InputEventKey.new()
	ev.keycode = keycode
	ev.physical_keycode = keycode
	ev.pressed = true
	Input.parse_input_event(ev)
	await get_tree().create_timer(hold_ms / 1000.0, true).timeout
	var up := InputEventKey.new()
	up.keycode = keycode
	up.physical_keycode = keycode
	up.pressed = false
	Input.parse_input_event(up)


func look(dx: float, dy: float) -> void:
	# Send one mouse motion of (dx, dy) pixels, as a player moving the mouse would. It never moves the real cursor.
	var ev := InputEventMouseMotion.new()
	var center := get_viewport().get_visible_rect().size / 2.0
	ev.position = center
	ev.global_position = center
	ev.relative = Vector2(dx, dy)
	ev.screen_relative = Vector2(dx, dy)
	ev.velocity = Vector2(dx, dy) * 60.0
	ev.screen_velocity = ev.velocity
	Input.parse_input_event(ev)


func click(button: MouseButton = MOUSE_BUTTON_LEFT, position: Vector2 = Vector2(-1, -1)) -> void:
	# Press and release a mouse button at a viewport position (the center by default).
	var at := position if position.x >= 0.0 else get_viewport().get_visible_rect().size / 2.0
	for pressed in [true, false]:
		var ev := InputEventMouseButton.new()
		ev.button_index = button
		ev.pressed = pressed
		ev.position = at
		ev.global_position = at
		Input.parse_input_event(ev)
		await get_tree().process_frame


# --- Finishing -------------------------------------------------------------------------------------------------------

func finish() -> void:
	# Write results.json (finished: true) and end the run.
	_finish(true)


func _finish(finished: bool) -> void:
	if _finished:
		return
	_finished = true
	_write_results(finished)
	get_tree().quit()


func _collect_errors() -> Array:
	var errors: Array = []
	var p := out_dir().path_join("errors.log")
	if FileAccess.file_exists(p):
		for line in FileAccess.get_file_as_string(p).split("\n", false):
			if line.strip_edges() != "":
				errors.append(line.strip_edges())
	return errors


func _write_results(finished: bool) -> void:
	var out := {
		"reports": _reports,
		"frames": _frames,
		"frame_warnings": _frame_warnings,
		"errors_seen": _collect_errors(),
		"duration_ms": Time.get_ticks_msec() - _start_ms,
		"finished": finished,
	}
	var f := FileAccess.open(out_dir().path_join("results.json"), FileAccess.WRITE)
	if f != null:
		f.store_string(JSON.stringify(out, "  "))
		f.close()


func _exit_tree() -> void:
	# The run ended before finish(): leave the partial results.
	if not _finished:
		_finished = true
		_write_results(false)
