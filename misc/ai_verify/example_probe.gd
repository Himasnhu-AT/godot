# Example --ai-verify probe: boots the game, looks around, walks forward and reports what happened.
#
#   GODOT_BIN=/path/to/godot misc/ai_verify/run_verify.sh --project /path/to/game misc/ai_verify/example_probe.gd
#
# It extends probe_base.gd next to it; inside a project, copy both files and extend by res:// path instead.
extends "probe_base.gd"

const FORWARD_ACTION := "move_forward" # Change to your Input Map's names.
const WALK_MS := 1500


func _ready() -> void:
	super._ready()
	await settle(2)
	report_runtime()
	dump_tree(3)
	save_frame("00_start")

	var start = player_position()
	report("player_found", start != null)
	if start != null:
		report("start_position", str(start))
		if InputMap.has_action(FORWARD_ACTION):
			await hold(FORWARD_ACTION, WALK_MS)
			await settle_physics(2)
			var end = player_position()
			report("end_position", str(end))
			report("moved", start.distance_to(end) > 0.5)
		else:
			report("missing_action", FORWARD_ACTION)

	look(120.0, 0.0)
	await settle()
	save_frame("01_after_walk")
	report("fps", Engine.get_frames_per_second())
	report("draw_calls", Performance.get_monitor(Performance.RENDER_TOTAL_DRAW_CALLS_IN_FRAME))
	finish()
