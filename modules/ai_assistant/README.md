# AI Assistant module (fork-only)

Editor-only module that adds:

- an in-editor AI agent (chat dock) with your own API keys for Anthropic, OpenAI, Google Gemini, Moonshot Kimi,
  OpenRouter, DeepSeek, Ollama or any OpenAI-compatible server;
- an MCP server inside the editor, so external agents (Claude Code, Codex, Gemini CLI, Cursor...) can drive it;
- an MCP client, so the in-editor agent can use tools from other MCP servers.

Every tool call, from the chat or from MCP, goes through one queue (`core/ai_ops_executor`) that runs on the main
thread and applies the approval policy. Scene edits are undoable ("AI: ..." actions).

## Layout and ownership (milestone 1)

| Path | Owner | Notes |
|---|---|---|
| `core/ai_types.h`, `core/ai_tool.h`, `core/ai_tool_registry.h`, `core/ai_ops_executor.h`, `core/ai_approval_policy.h`, `core/ai_settings.h`, `core/ai_credentials.h`, `net/sse_parser.h`, `net/ai_http_stream.h`, `providers/ai_provider.h`, `mcp/mcp_types.h` | W0 (lead) | **Frozen contract.** Ask the lead before changing. |
| `net/`, `providers/` | W1 | HTTP streaming transport and provider adapters. |
| `core/ai_tool_registry.cpp`, `core/ai_ops_executor.cpp`, `core/ai_approval_policy.cpp`, `editor/tools/`, `editor/ai_debug_bridge.*` | W2 | Editor tools. Also `editor/debugger/script_editor_debugger.*` (runtime_error signal). |
| `mcp/mcp_server.*`, `mcp/mcp_protocol.*`, `mcp/mcp_stdio_bridge.*`, `net/http_server_lite.*`, `core/ai_instance_registry.*` | W3 | MCP server and stdio bridge. Also `main/main.cpp` (`--mcp-port`, `--mcp-stdio`). |
| `mcp/mcp_client*.*` | W4 | MCP client. |
| `agent/`, `editor/ai_chat_dock.*`, `editor/ai_settings_dialog.*`, `core/ai_credentials.cpp` | W5 | Agent loop and UI. |
| `.github/workflows/fork_*.yml`, `.github/UPSTREAM_PIN`, `misc/fork/` | W6 | Fork CI and upstream sync. |
| `editor/ai_assistant_plugin.*`, `register_types.*`, `FORK.md` | W7 | Integration. |

## Build and test

```sh
memgate -- scons platform=macos target=editor dev_build=yes tests=yes vulkan=no accesskit=no angle=no -j6
bin/godot.macos.editor.dev.arm64 --test --test-case="*[AI]*"
```

End to end: start an editor with `--mcp-port 6571`, then pipe JSON-RPC lines into
`bin/godot.macos.editor.dev.arm64 --mcp-stdio --path <project>` (see FORK.md for client setup).

All classes are internal (not registered for scripting), so the module needs no `doc_classes/` XML.
