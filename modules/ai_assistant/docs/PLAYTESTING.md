# Playtesting with AI: the game_* tools

These tools let an AI agent play the game that the editor is running: look at it, press its inputs, read and tweak the
live scene tree, and read what it prints. They work for the in-editor agent and for external agents connected
over MCP (Claude Code, Codex, Gemini CLI...), because they are ordinary tools in the editor's tool registry.

## How it works

`game_run` starts the game from the editor, as the Play button does. The game connects back to the editor's remote
debugger. Inside the game process, a small bridge (`runtime/ai_game_bridge.cpp`) registers the `ai` debugger message
capture. The editor-side debugger plugin (`editor/ai_game_debugger_plugin.cpp`) sends it requests and matches the
replies. Nothing is added to your project and nothing is exported: the bridge exists only in a game started from this
editor with the debugger attached.

| Tool | Risk | What it does |
|---|---|---|
| `game_run {wait_ready: true}` | execute | Starts the game and answers once it is connected and its main scene is loaded. Also `scene`, `headless`, `timeout_ms`. |
| `game_status` | read | fps, frame counters, current scene, paused, window size, mouse mode, `has_renderer`, the game's Input Map actions. |
| `game_screenshot {max_size?, format?}` | read | The game's root viewport after the next drawn frame, as JPEG (default) or PNG. |
| `game_input {steps}` | runtime | Plays input steps across frames and answers when the whole sequence is done. |
| `game_get_tree {root?, depth?, type?, name_contains?}` | read | The **live** scene tree with classes, script classes, global positions and absolute paths. |
| `game_get_properties {node_path, properties?}` | read | A summary (position, rotation, velocity, `is_on_floor`, visibility, script, children) or the named properties. |
| `game_set_properties {node_path, properties}` | runtime | Changes the live game only (teleport, health, debug flags). Scene files are untouched. |
| `game_call_method {node_path, method, args?}` | execute | Calls a method and returns its result. Runs game code. |
| `game_wait {ms? \| frames?}` | read | Lets the game run, then answers. |
| `game_get_output {since_id?, limit?, errors_only?}` | read | What the game printed, its errors and warnings (with script file and line), and start/stop markers. |
| `game_stop` | execute | Stops the game. |

`runtime` means "affects only the running game session, nothing persistent": it runs without asking in the
`auto_undoable` and `auto_except_destructive` approval modes, and asks in `ask_always`.

Requests time out after 10 s (plus the length of an input sequence or a wait). If the game is paused at a breakpoint,
frozen, or still loading, the tool says so instead of hanging.

### Input steps

`game_input` takes `steps`, played one after the other:

```jsonc
{"type": "action", "action": "move_forward", "hold_ms": 800, "strength": 1.0}
{"type": "key", "key": "Space", "hold_ms": 100}            // also "keycode": 32, "shift"/"ctrl"/"alt": true, "Shift+W"
{"type": "mouse_motion", "relative": [200, 0], "duration_ms": 300}   // camera look; or "position": [x, y]
{"type": "mouse_button", "button": "left", "position": [640, 360], "hold_ms": 50}   // right, middle, wheel_up, wheel_down
{"type": "wait", "ms": 500}                                 // or "frames": 30
```

- `hold_ms` defaults to 100 (50 for mouse buttons). A press and its release never land in the same frame.
- `hold_frames` holds for a number of frames instead of milliseconds. Holds in ms follow the wall clock, so a game
  running at 2 fps while it loads gets only a few frames of input; frame counts do not depend on the frame rate.
- `"pressed": true` keeps an action, key or button held across the following steps (run forward while turning the
  camera); `"pressed": false` releases it. Anything still held is released at the end of the sequence.
- Unknown actions are refused with the list of the game's actions, so a typo costs one call.
- At most 200 steps and 60 s per call.

### Headless games

A headless editor (`--headless`) starts its games headless too (`headless` defaults to the editor's own mode), because a
game window would take the focus and possibly the mouse. Headless games have **no renderer**: `game_screenshot` fails
with a clear message and `game_status` reports `has_renderer: false`. Everything else works, including physics and
input. Pass `headless: false` to get a window you can screenshot; only do that when a window on screen is acceptable.

## The play loop

1. `game_run {wait_ready: true}`: the reply includes the scene, whether screenshots work, and the input actions.
   "Ready" means the main scene is loaded and the bridge answers. Many games then run their own loading phase
   (streamed worlds, loading screens) with the player disabled: wait until the player's `can_process` is true in
   `game_get_properties` (and `game_status` shows a normal fps) before you send input.
2. `game_get_tree {type: "CharacterBody3D"}` (or `name_contains: "player"`) to find the player and the camera. Keep
   the absolute paths it prints.
3. `game_screenshot` (when `has_renderer` is true) and `game_get_properties {node_path: <player>}` to see the start state.
4. `game_input` with one short intention at a time: walk 800 ms, turn 90 degrees, jump.
5. Observe: `game_get_properties` (did `global_position` change? `is_on_floor`?), `game_screenshot`, `game_get_output
   {since_id}` for new errors.
6. Repeat 4-5. When something is wrong, read the script, fix it with the editor tools, `game_stop`, `game_run` again.

### Tips

- **Hold durations.** Movement needs long holds: 500-2000 ms. Taps (100 ms) are for jump, interact, menu keys.
- **Camera look.** Mouse-look games read `InputEventMouseMotion.relative`; `mouse_motion {relative: [dx, dy]}` turns the
  camera (often 0.1-0.3 degrees per pixel). Spread big turns with `duration_ms` so smoothing scripts see several events.
  Games with `camera_left`/`camera_right` actions can be turned with actions instead.
- **Captured mouse.** `game_status` shows `mouse_mode`; injected events work whatever the mode, and nothing moves the
  real cursor.
- **Find things by type, not by guessing paths.** `game_get_tree {type: "Camera3D"}`, `{name_contains: "enemy"}`.
  Script classes work as types (`{type: "Player"}`).
- **Assert inequalities.** Positions after a hold vary by a few centimeters between runs (holds are wall-clock). Check
  "moved more than 1 m forward", not an exact value.
- **Errors.** Check `game_get_output {errors_only: true}` after each action; `editor_get_errors {source: "runtime"}`
  has the full stack.
- **Shortcuts for testing.** `game_set_properties` teleports the player (`global_position`), and
  `game_call_method` triggers game logic (`take_damage`, `open_door`) to reach a state quickly.
- **Pacing.** `game_wait {ms: 1000}` lets a fall, an animation or a loading screen finish before you look.

## Use it from Claude Code

```sh
# Start the editor with the MCP server (or enable it in Editor Settings > AI Assistant > MCP Server):
godot --editor --path /path/to/game --mcp-port 6570
# Register the stdio bridge once:
claude mcp add godot -- /path/to/godot --mcp-stdio --path /path/to/game
```

Ready-to-paste prompt:

```text
Playtest this Godot game through the godot MCP tools.
1. game_run {"wait_ready": true}. Note the input actions and whether screenshots work (has_renderer).
2. Find the player and the camera with game_get_tree {"type": "CharacterBody3D"} and {"type": "Camera3D"}.
3. Take a game_screenshot if available and read the player's state with game_get_properties.
4. Play for a while with game_input: walk forward 1500 ms, turn the camera with mouse_motion, walk again, jump.
   After every game_input, check the player's global_position / is_on_floor and game_get_output {"errors_only": true}.
5. Report: what worked, what looked or behaved wrong (with screenshots), and every error with its script file and line.
6. If you find a bug, fix the script, game_stop, game_run again and show that the same steps now work.
Finish with game_stop.
```

## Compatibility with Summer's autopilot

Projects made with Summer Engine may ship `tests/autopilot/` (`run.sh`, `probe_base.gd`, `autopilot.gd`): a GDScript probe
that boots the game, presses Input Map actions, saves frames and writes `results.json`. The game_* tools are the
interactive counterpart: the same actions (`press(action, hold_ms)` is `game_input {type: "action", hold_ms}`), the same
rule that frames exist only with a renderer (`settle()` before the first frame is what `game_screenshot` does by waiting
for the next drawn frame), and the same advice to assert inequalities. Use the probe for repeatable checks in CI and
the tools when an agent explores the game.

## Example: Ironvale

Ironvale (a large streamed open world) tested with these tools from a headless editor, headless game:

- `game_run {wait_ready: true}` answered in under 1 s with the 11 actions (`move_forward`, `sprint`, `jump`,
  `camera_left`...). The world is generated after that: the first `game_get_tree {type: "CharacterBody3D"}` found
  nothing, a second one 2 s later found `/root/Ironvale/Player (IronvalePlayer)` and 16 horses.
- The player stayed `process_mode: "disabled"` (`can_process: false`) behind the loading screen for about 10 s, at
  1-2 fps; input sent then is lost. Once `can_process` was true (145 fps), `move_forward` for 1500 ms moved the player
  6 m on the ground (`is_on_floor: true`), and sprint + forward + jump moved it again.
- The camera is `/root/Ironvale/CameraRig/PitchPivot/SpringArm3D/Camera3D` (`ThirdPersonAdventureCamera`).

## Limits

- One game at a time: with several instances (Debug > Run Multiple Instances), requests go to the first connected one.
- `game_screenshot` needs a renderer; it captures the root viewport (what the window shows), not sub-viewports. It has
  only been exercised without a renderer (the clear error) and through its encoder in unit tests; a windowed run that
  takes a real frame has not been verified yet.
- A request answered while the game is stopped at a breakpoint times out; continue the game first.
