# misc/ai_verify: let an AI play the game

`--ai-verify` runs a project as a normal game with a probe script that can look (save frames, read the scene tree),
act (input actions, keys, mouse motion) and report (`results.json`). It is meant for agents and CI: the window is
parked off-screen and never takes focus, the real mouse is never captured, audio is silent, and `user://` is
isolated, so a run is repeatable and never touches real saves.

It is compatible with Summer Engine's `--summer-verify`: the `--summer-verify*` spellings work, the probe is
`/root/SummerProbe`, and `summer_out_dir` / `summer_max_seconds` are set, so a Summer project's
`tests/autopilot/run.sh` runs unchanged with `SUMMER_BIN=<this engine>`.

## Files

| File | What it is |
|---|---|
| `probe_base.gd` | Base class for probes. Same API as Summer's (`report`, `settle`, `has_renderer`, `settle_physics`, `settle_navigation`, `save_frame`, `dump_tree`, `press`, `key`, `finish`) plus `hold`, `hold_frames`, `look`, `click`, `wait_seconds`, `wait_frames`, `node`, `find_player`, `player_position` and `report_runtime`. |
| `example_probe.gd` | A probe that boots the game, walks forward, looks around and saves two frames. |
| `run_verify.sh` | Imports the project if needed, runs a probe and prints a PASSED/FAILED verdict. |

## Run it

```sh
GODOT_BIN=bin/godot.macos.editor.dev.arm64 misc/ai_verify/run_verify.sh --project /path/to/game my_probe.gd
```

Or call the engine directly (an editor build; the module is editor-only):

```sh
godot --path /path/to/game --ai-verify probe.gd --ai-verify-out /tmp/run --ai-verify-max 40
```

| Flag | Meaning |
|---|---|
| `--ai-verify <probe.gd>` | Probe script: absolute, relative to the folder you started in, or `res://`. |
| `--ai-verify-out <dir>` | Output folder (default: a temporary folder, printed at start). |
| `--ai-verify-max <seconds>` | Probe budget, default 20. |
| `--ai-verify-user-root <dir>` | Where `user://` lives instead of `<out>/user`. |

`--flag=value` works too, and every flag has a `--summer-verify...` alias. Arguments after `--` go to the game.

## What you get

`<out>/results.json`:

```json
{ "reports": {}, "frames": ["00_start.jpg"], "frame_warnings": [], "errors_seen": [],
  "duration_ms": 1939, "finished": true }
```

- `errors_seen`: every error the engine logged, one line each, `LEVEL|file:line|function|code|rationale`, where LEVEL
  is `ERROR`, `WARNING`, `SCRIPT ERROR` or `SHADER ERROR` (also in `<out>/errors.log` as they happen).
- `finished: false`: the probe never called `finish()`. `reports._timeout` means the probe ran out of its budget;
  `reports._engine_timeout` means the engine ended the run; `reports._probe_failed_to_start` means the probe script
  did not load (its parse errors are in `errors_seen`).

## Guarantees

- The game window is borderless, unfocused and parked at (-32000, -32000); if the game moves it or asks for full
  screen, the runner puts it back. On macOS the app is never activated, so it doesn't take focus from your terminal.
- The game may ask for `MOUSE_MODE_CAPTURED`; the effective mode stays `MOUSE_MODE_VISIBLE` and the real cursor is
  never grabbed or warped. A game that reads mouse motion only while captured ignores `look()` because of this;
  drive its camera with input actions (or joypad axes) instead.
- Audio uses the Dummy driver. `AudioServer` still mixes, so bus peak levels can be asserted.
- `user://` is `<out>/user/...` (the OS data folder is moved under it, so the full path ends in the usual
  `.../app_userdata/<project>`). Each run starts with no saves and an empty shader cache.
- The run ends by itself: `max + 10` seconds after the first frame the main loop quits; if the main thread is stuck,
  the process is killed 20 seconds later (exit code 137). A `results.json` is always left behind.

## Writing a probe

```gdscript
extends "res://tests/ai_verify/probe_base.gd" # Copy probe_base.gd into the project, or extend it by absolute path.

func _ready() -> void:
	super._ready()           # Starts the budget timer.
	await settle(2)          # Wait for real frames before the first capture.
	save_frame("00_start")
	var start = player_position()
	await hold_frames("move_forward", 60)
	report("moved", player_position().distance_to(start) > 1.0)
	finish()
```

Assert inequalities, not exact positions; wait on physics frames, not timers, when you want repeatable results; and
call `settle()` before `save_frame()`.
