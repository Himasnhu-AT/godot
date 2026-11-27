#!/usr/bin/env python3
"""Scripted MCP server over stdio (newline-delimited JSON-RPC) for the ai_assistant MCP client tests.

Tools are listed on two pages. After notifications/initialized it sends the client a "ping" request; the
"ping_status" tool reports whether the client answered it. The "exit" tool makes the process exit, to test
crash detection. Two unlisted tools help process tests: "get_env" returns an environment variable ("<unset>" when
missing) and "get_pid" returns the process id. With --ignore-eof the process keeps running after stdin closes.
"""

import json
import os
import sys
import time

SUPPORTED_VERSIONS = ["2025-11-25", "2025-06-18", "2025-03-26"]

PAGE_1 = [
    {
        "name": "echo",
        "description": "Returns its text.",
        "inputSchema": {"type": "object", "properties": {"text": {"type": "string"}}, "required": ["text"]},
    },
    {
        "name": "ping_status",
        "description": "Whether the client answered the server's ping.",
        "inputSchema": {"type": "object", "properties": {}},
    },
]

PAGE_2 = [
    {
        "name": "add",
        "description": "Adds two integers.",
        "inputSchema": {
            "type": "object",
            "properties": {"a": {"type": "integer"}, "b": {"type": "integer"}},
            "required": ["a", "b"],
        },
        "annotations": {"readOnlyHint": True},
    },
    {
        "name": "exit",
        "description": "Exits the server process.",
        "inputSchema": {"type": "object", "properties": {}},
    },
]


def send(message):
    sys.stdout.write(json.dumps(message) + "\n")
    sys.stdout.flush()


def text_result(request_id, text, is_error=False, structured=None):
    result = {"content": [{"type": "text", "text": text}], "isError": is_error}
    if structured is not None:
        result["structuredContent"] = structured
    send({"jsonrpc": "2.0", "id": request_id, "result": result})


def main():
    pong_received = False
    for raw in sys.stdin:
        raw = raw.strip()
        if not raw:
            continue
        message = json.loads(raw)
        method = message.get("method")
        request_id = message.get("id")
        params = message.get("params") or {}

        if method is None:
            if request_id == "srv-ping" and "result" in message:
                pong_received = True
            continue

        if method == "initialize":
            requested = params.get("protocolVersion")
            version = requested if requested in SUPPORTED_VERSIONS else SUPPORTED_VERSIONS[0]
            result = {
                "protocolVersion": version,
                "capabilities": {"tools": {"listChanged": True}},
                "serverInfo": {"name": "fake-mcp", "version": "1.0"},
            }
            send({"jsonrpc": "2.0", "id": request_id, "result": result})
        elif method == "notifications/initialized":
            sys.stderr.write("fake-mcp: initialized\n")
            sys.stderr.flush()
            send({"jsonrpc": "2.0", "id": "srv-ping", "method": "ping"})
        elif method == "tools/list":
            if params.get("cursor") == "page-2":
                send({"jsonrpc": "2.0", "id": request_id, "result": {"tools": PAGE_2}})
            else:
                send({"jsonrpc": "2.0", "id": request_id, "result": {"tools": PAGE_1, "nextCursor": "page-2"}})
        elif method == "tools/call":
            name = params.get("name")
            args = params.get("arguments") or {}
            if name == "echo":
                text_result(request_id, str(args.get("text", "")))
            elif name == "ping_status":
                text_result(request_id, "pong received" if pong_received else "no pong")
            elif name == "add":
                total = args["a"] + args["b"]
                text_result(request_id, json.dumps(total), structured={"sum": total})
            elif name == "exit":
                sys.exit(3)
            elif name == "get_env":
                text_result(request_id, os.environ.get(str(args.get("name", "")), "<unset>"))
            elif name == "get_pid":
                text_result(request_id, str(os.getpid()))
            else:
                text_result(request_id, "Unknown tool: " + str(name), is_error=True)
        elif request_id is not None:
            send({"jsonrpc": "2.0", "id": request_id, "error": {"code": -32601, "message": "Method not found"}})


if __name__ == "__main__":
    main()
    if "--ignore-eof" in sys.argv[1:]:
        while True:
            time.sleep(1)
