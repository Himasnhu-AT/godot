# Himasnhu-AT/godot: Godot with a built-in AI assistant

This is a fork of [godotengine/godot](https://github.com/godotengine/godot). It adds an editor-only module,
[`modules/ai_assistant`](modules/ai_assistant/README.md), and keeps everything else as close to upstream as
possible so upstream merges stay easy.

- **Upstream pin:** [`.github/UPSTREAM_PIN`](.github/UPSTREAM_PIN) records the upstream commit this fork is based on.
- **Sync:** a daily workflow merges upstream `master` into a `sync/upstream-*` branch and opens a PR **in this fork**.
  See [`misc/fork/README.md`](misc/fork/README.md).
- **Never** open a PR, issue or push against `godotengine/godot` from this fork. Run `gh repo set-default Himasnhu-AT/godot`
  and always pass `--repo Himasnhu-AT/godot` to `gh`.

## What the fork adds

### 1. In-editor AI agent (the "AI Assistant" dock)
A chat dock (right side) that can read and edit the open project through editor tools. It works with your own API keys:

| Provider | Wire format | Key (environment variable or AI settings) |
|---|---|---|
| Anthropic (Claude) | Messages API | `ANTHROPIC_API_KEY` |
| OpenAI | Responses API | `OPENAI_API_KEY` |
| Google Gemini | generateContent (SSE) | `GEMINI_API_KEY` or `GOOGLE_API_KEY` |
| Moonshot Kimi | OpenAI-compatible | `MOONSHOT_API_KEY` |
| OpenRouter, DeepSeek | OpenAI-compatible | `OPENROUTER_API_KEY`, `DEEPSEEK_API_KEY` |
| Ollama (local) and any OpenAI-compatible server | OpenAI-compatible | none, or `AI_CUSTOM_API_KEY` |

Keys saved from the dock's settings dialog go to `<editor data dir>/ai_assistant/credentials.cfg` (owner-only). They are
never written to the project or to `editor_settings-*.tres`. An environment variable takes precedence over the file.

### 2. MCP server inside the editor
External agents (Claude Code, Codex, Gemini CLI, Cursor...) can drive the running editor with the same tools.

- Turn it on in **Editor Settings → AI Assistant → MCP Server → Enabled**, or start the editor with `--mcp-port <port>`.
  The default port is 6570, and the server listens on 127.0.0.1 only.
- **stdio (recommended):** the editor binary is its own bridge, and it finds the running editor for the project:
  ```sh
  claude mcp add godot -- /path/to/godot --mcp-stdio --path /path/to/project
  ```
- **Streamable HTTP:** `http://127.0.0.1:6570/mcp` with `Authorization: Bearer <token>`. The AI settings dialog copies the
  URL, the token and a ready-made `claude mcp add --transport http ...` command. The token survives editor restarts.
  The dialog can rotate it.

Scene edits are undoable ("AI: ..." in the history). Calls that write files, run the game or delete nodes ask for approval
in the dock, depending on **AI Assistant → Agent → Approval Mode**.

### 3. MCP client
The in-editor agent can also use tools from other MCP servers. List them in
`<editor data dir>/ai_assistant/mcp_servers.json`, which uses the same format as Claude's config:
```json
{ "mcpServers": { "github": { "command": "npx", "args": ["-y", "@modelcontextprotocol/server-github"], "env": { "GITHUB_TOKEN": "${GITHUB_TOKEN}" } } } }
```
Their tools appear as `mcp__<server>__<tool>` and always ask for approval.

### 4. Playtesting: let an AI play the game
`--ai-verify <probe.gd>` runs a project as a real game (renderer on, window parked off-screen and never focused, mouse
never captured, silent audio, `user://` isolated) with a probe script at `/root/SummerProbe` that saves frames, sends
input and writes `results.json`; every engine error lands in `errors_seen`. The run always ends by itself.

```sh
GODOT_BIN=bin/godot.macos.editor.dev.arm64 misc/ai_verify/run_verify.sh --project /path/to/game my_probe.gd
```

Summer Engine projects work unchanged: `--summer-verify*` is an alias, so `SUMMER_BIN=<this binary> bash
tests/autopilot/run.sh` runs their autopilot. See [`misc/ai_verify/README.md`](misc/ai_verify/README.md).

## Building (macOS)
```sh
memgate -- scons platform=macos target=editor dev_build=yes tests=yes vulkan=no accesskit=no angle=no -j6
bin/godot.macos.editor.dev.arm64 --test --test-case="*[AI]*"
```
Drop `vulkan=no accesskit=no angle=no` once their SDKs are installed (see the upstream compiling docs).

## Roadmap
- **M2:** external CLI agents (Claude Code, Gemini CLI, Codex) as a backend of the dock; keychain storage for keys;
  per-turn checkpoints; headless tool execution when no editor is open.
