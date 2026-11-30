#!/usr/bin/env python3
"""Minimal newline-delimited JSON-RPC MCP server used by the MCP plugin tests.

It intentionally uses only the Python standard library and stays close to the
wire format documented by the Model Context Protocol:

    {"jsonrpc":"2.0","id":1,"method":"initialize",...}
    {"jsonrpc":"2.0","method":"notifications/initialized"}
    {"jsonrpc":"2.0","id":2,"method":"tools/list"}
    {"jsonrpc":"2.0","id":3,"method":"tools/call",
     "params":{"name":"echo","arguments":{"text":"hi"}}}

tools/list is paginated (3 tools per page) so the client has to follow
``nextCursor`` until it is absent.

Run it directly (stdin/stdout are the transport):

    python3 tests/mock_mcp_server.py
"""

from __future__ import annotations

import json
import os
import sys
import time

PAGE_SIZE = 3

TOOLS = [
    {
        "name": "echo",
        "description": "Echo the given text back to the caller.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "text": {"type": "string", "description": "Text to echo"},
            },
            "required": ["text"],
            "additionalProperties": False,
        },
    },
    {
        "name": "add",
        "description": "Add two integers.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "a": {"type": "integer"},
                "b": {"type": "integer"},
            },
            "required": ["a", "b"],
            "additionalProperties": False,
        },
    },
    {
        "name": "multi_text",
        "description": "Return several text content blocks.",
        "inputSchema": {
            "type": "object",
            "properties": {},
            "additionalProperties": False,
        },
    },
    {
        "name": "fail",
        "description": "Always return an isError result.",
        "inputSchema": {
            "type": "object",
            "properties": {},
            "additionalProperties": False,
        },
    },
    {
        "name": "env",
        "description": "Return an environment variable from the server process.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "name": {"type": "string"},
            },
            "required": ["name"],
            "additionalProperties": False,
        },
    },
    {
        "name": "cwd",
        "description": "Return the server process working directory.",
        "inputSchema": {
            "type": "object",
            "properties": {},
            "additionalProperties": False,
        },
    },
    {
        "name": "sleep",
        "description": "Sleep for the requested number of milliseconds.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "ms": {"type": "number"},
            },
            "required": ["ms"],
            "additionalProperties": False,
        },
    },
]


def send(payload: dict) -> None:
    sys.stdout.write(json.dumps(payload, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def send_result(request_id, result) -> None:
    send({"jsonrpc": "2.0", "id": request_id, "result": result})


def send_error(request_id, code: int, message: str) -> None:
    send(
        {
            "jsonrpc": "2.0",
            "id": request_id,
            "error": {"code": code, "message": message},
        }
    )


def tools_page(cursor) -> dict:
    try:
        start = int(cursor) if cursor not in (None, "") else 0
    except (TypeError, ValueError):
        start = 0
    start = max(0, start)
    end = min(start + PAGE_SIZE, len(TOOLS))
    page = {"tools": TOOLS[start:end]}
    if end < len(TOOLS):
        page["nextCursor"] = str(end)
    return page


def handle_tools_call(params: dict):
    name = params.get("name")
    arguments = params.get("arguments") or {}
    if not isinstance(arguments, dict):
        return None, "arguments must be an object"

    if name == "echo":
        text = arguments.get("text", "")
        return {"content": [{"type": "text", "text": str(text)}]}, None
    if name == "add":
        try:
            total = int(arguments.get("a", 0)) + int(arguments.get("b", 0))
        except (TypeError, ValueError):
            return None, "a and b must be integers"
        return {"content": [{"type": "text", "text": str(total)}]}, None
    if name == "multi_text":
        return {
            "content": [
                {"type": "text", "text": "first"},
                {"type": "text", "text": "second"},
            ]
        }, None
    if name == "fail":
        return {
            "content": [{"type": "text", "text": "intentional failure"}],
            "isError": True,
        }, None
    if name == "env":
        variable = str(arguments.get("name", ""))
        return {
            "content": [
                {"type": "text", "text": os.environ.get(variable, "<unset>")}
            ]
        }, None
    if name == "cwd":
        return {"content": [{"type": "text", "text": os.getcwd()}]}, None
    if name == "sleep":
        try:
            milliseconds = float(arguments.get("ms", 0))
        except (TypeError, ValueError):
            return None, "ms must be a number"
        time.sleep(max(0.0, milliseconds) / 1000.0)
        return {
            "content": [{"type": "text", "text": f"slept {milliseconds} ms"}]
        }, None
    return None, f"unknown tool: {name}"


def main() -> int:
    for raw_line in sys.stdin:
        line = raw_line.strip()
        if not line:
            continue
        try:
            message = json.loads(line)
        except json.JSONDecodeError as exc:
            print(f"mock_mcp_server: bad JSON: {exc}", file=sys.stderr)
            continue
        if not isinstance(message, dict) or "id" not in message:
            # Notifications (including notifications/initialized) need no reply.
            continue

        request_id = message.get("id")
        method = message.get("method")
        if method == "initialize":
            params = message.get("params") or {}
            send_result(
                request_id,
                {
                    "protocolVersion": params.get("protocolVersion", "2024-11-05"),
                    "capabilities": {"tools": {"listChanged": False}},
                    "serverInfo": {"name": "mock-mcp-server", "version": "1.0.0"},
                },
            )
        elif method == "tools/list":
            params = message.get("params") or {}
            send_result(request_id, tools_page(params.get("cursor")))
        elif method == "tools/call":
            result, error = handle_tools_call(message.get("params") or {})
            if error:
                send_error(request_id, -32602, error)
            else:
                send_result(request_id, result)
        elif method == "ping":
            send_result(request_id, {})
        else:
            send_error(request_id, -32601, f"method not found: {method}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except BrokenPipeError:
        raise SystemExit(0)
    except KeyboardInterrupt:
        raise SystemExit(130)
