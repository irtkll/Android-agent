#!/usr/bin/env python3
"""Minimal MCP Streamable HTTP server used by the MCP plugin tests.

The server implements the subset the plugin needs:

* ``POST /mcp`` with JSON-RPC 2.0 requests.
* ``Mcp-Session-Id`` assignment on ``initialize`` and validation afterwards.
* Plain ``application/json`` responses and ``text/event-stream`` responses.
* Paginated ``tools/list`` (2 tools per page, three pages).
* ``notifications/initialized`` answered with ``202 Accepted``.

Run it with ``--port 0`` and read the ``MOCK_MCP_HTTP_PORT=...`` line printed
on stdout to discover the listening port.
"""

from __future__ import annotations

import argparse
import json
import secrets
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PAGE_SIZE = 2
PROTOCOL_VERSION = "2025-03-26"

TOOLS = [
    {
        "name": "echo",
        "description": "Echo the given text back to the caller.",
        "inputSchema": {
            "type": "object",
            "properties": {"text": {"type": "string"}},
            "required": ["text"],
            "additionalProperties": False,
        },
    },
    {
        "name": "add",
        "description": "Add two integers.",
        "inputSchema": {
            "type": "object",
            "properties": {"a": {"type": "integer"}, "b": {"type": "integer"}},
            "required": ["a", "b"],
            "additionalProperties": False,
        },
    },
    {
        "name": "sse",
        "description": "Return the text over an SSE response.",
        "inputSchema": {
            "type": "object",
            "properties": {"text": {"type": "string"}},
            "additionalProperties": False,
        },
    },
    {
        "name": "headers",
        "description": "Return the configured X-Test-Header request header.",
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
            "properties": {"ms": {"type": "number"}},
            "required": ["ms"],
            "additionalProperties": False,
        },
    },
]

SSE_TOOLS = {"sse"}

SESSIONS = set()
SESSIONS_LOCK = threading.Lock()
REQUIRE_SESSION = True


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


def call_tool(name: str, arguments: dict, headers: dict):
    if name == "echo":
        return {"content": [{"type": "text", "text": str(arguments.get("text", ""))}]}
    if name == "add":
        try:
            total = int(arguments.get("a", 0)) + int(arguments.get("b", 0))
        except (TypeError, ValueError):
            return None
        return {"content": [{"type": "text", "text": str(total)}]}
    if name == "sse":
        return {
            "content": [
                {"type": "text", "text": "sse:" + str(arguments.get("text", "ok"))}
            ]
        }
    if name == "headers":
        value = headers.get("x-test-header", "<missing>")
        return {"content": [{"type": "text", "text": value}]}
    if name == "sleep":
        try:
            milliseconds = float(arguments.get("ms", 0))
        except (TypeError, ValueError):
            return None
        time.sleep(max(0.0, milliseconds) / 1000.0)
        return {"content": [{"type": "text", "text": f"slept {milliseconds} ms"}]}
    return None


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "mock-mcp-http/1.0"

    def log_message(self, format, *args):  # noqa: A002 - stdlib signature
        sys.stderr.write("mock_mcp_http: " + (format % args) + "\n")
        sys.stderr.flush()

    def _read_body(self) -> bytes:
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            length = 0
        return self.rfile.read(max(0, length)) if length else b""

    def _send_json(self, payload, status: int = 200, session_id=None) -> None:
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        if session_id:
            self.send_header("Mcp-Session-Id", session_id)
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def _send_empty(self, status: int, session_id=None) -> None:
        self.send_response(status)
        self.send_header("Content-Length", "0")
        if session_id:
            self.send_header("Mcp-Session-Id", session_id)
        self.end_headers()

    def _send_sse(self, payload, session_id=None, prelude=False) -> None:
        chunks = []
        if prelude:
            # A server notification before the actual response must be
            # ignored by the client instead of being treated as the reply.
            prelude_payload = {
                "jsonrpc": "2.0",
                "method": "notifications/progress",
                "params": {"progress": 0, "total": 1},
            }
            chunks.append(
                (
                    "event: message\n"
                    "data: " + json.dumps(prelude_payload, ensure_ascii=False) + "\n\n"
                ).encode("utf-8")
            )
        chunks.append(
            (
                "event: message\n"
                "data: " + json.dumps(payload, ensure_ascii=False) + "\n\n"
            ).encode("utf-8")
        )
        event = b"".join(chunks)
        # Deliberately use chunked encoding so the client's chunk decoder and
        # its SSE parser are both exercised.
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Transfer-Encoding", "chunked")
        if session_id:
            self.send_header("Mcp-Session-Id", session_id)
        self.end_headers()
        try:
            self.wfile.write(f"{len(event):x}\r\n".encode("ascii"))
            self.wfile.write(event)
            self.wfile.write(b"\r\n0\r\n\r\n")
            self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError):
            pass

    def _session_from_request(self):
        session_id = self.headers.get("Mcp-Session-Id")
        if not session_id:
            return None
        with SESSIONS_LOCK:
            return session_id if session_id in SESSIONS else None

    def _reject_session(self) -> None:
        self._send_json(
            {
                "jsonrpc": "2.0",
                "id": None,
                "error": {
                    "code": -32000,
                    "message": "missing or invalid Mcp-Session-Id",
                },
            },
            status=400,
        )

    def do_POST(self):  # noqa: N802 - stdlib naming
        if self.path.split("?", 1)[0] != "/mcp":
            self._send_empty(404)
            return
        raw = self._read_body()
        try:
            message = json.loads(raw.decode("utf-8")) if raw else None
        except (UnicodeDecodeError, json.JSONDecodeError):
            self._send_json(
                {
                    "jsonrpc": "2.0",
                    "id": None,
                    "error": {"code": -32700, "message": "parse error"},
                },
                status=400,
            )
            return
        if not isinstance(message, dict):
            self._send_json(
                {
                    "jsonrpc": "2.0",
                    "id": None,
                    "error": {"code": -32600, "message": "invalid request"},
                },
                status=400,
            )
            return

        method = message.get("method")
        request_id = message.get("id")
        has_id = "id" in message

        if method == "initialize":
            session_id = None
            if REQUIRE_SESSION:
                session_id = secrets.token_hex(12)
                with SESSIONS_LOCK:
                    SESSIONS.add(session_id)
            params = message.get("params") or {}
            result = {
                "protocolVersion": params.get("protocolVersion", PROTOCOL_VERSION),
                "capabilities": {"tools": {"listChanged": False}},
                "serverInfo": {"name": "mock-mcp-http", "version": "1.0.0"},
            }
            self._send_json(
                {"jsonrpc": "2.0", "id": request_id, "result": result},
                session_id=session_id,
            )
            return

        session_id = self._session_from_request()
        if REQUIRE_SESSION and not session_id:
            self._reject_session()
            return

        if not has_id:
            # notifications/initialized and other notifications.
            self._send_empty(202, session_id=session_id)
            return

        if method == "tools/list":
            params = message.get("params") or {}
            self._send_sse(
                {
                    "jsonrpc": "2.0",
                    "id": request_id,
                    "result": tools_page(params.get("cursor")),
                },
                session_id=session_id,
                prelude=True,
            )
            return

        if method == "tools/call":
            params = message.get("params") or {}
            name = params.get("name")
            arguments = params.get("arguments") or {}
            result = call_tool(str(name), arguments, self.headers)
            if result is None:
                self._send_json(
                    {
                        "jsonrpc": "2.0",
                        "id": request_id,
                        "error": {
                            "code": -32602,
                            "message": f"unknown tool or bad arguments: {name}",
                        },
                    },
                    session_id=session_id,
                )
            elif name in SSE_TOOLS:
                self._send_sse(
                    {"jsonrpc": "2.0", "id": request_id, "result": result},
                    session_id=session_id,
                    prelude=True,
                )
            else:
                self._send_json(
                    {"jsonrpc": "2.0", "id": request_id, "result": result},
                    session_id=session_id,
                )
            return

        if method == "ping":
            self._send_json(
                {"jsonrpc": "2.0", "id": request_id, "result": {}},
                session_id=session_id,
            )
            return

        self._send_json(
            {
                "jsonrpc": "2.0",
                "id": request_id,
                "error": {
                    "code": -32601,
                    "message": f"method not found: {method}",
                },
            },
            session_id=session_id,
        )

    def do_DELETE(self):  # noqa: N802 - stdlib naming
        session_id = self._session_from_request()
        if session_id:
            with SESSIONS_LOCK:
                SESSIONS.discard(session_id)
        self._send_empty(204)


def main() -> int:
    global REQUIRE_SESSION
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=0)
    parser.add_argument(
        "--no-session",
        action="store_true",
        help="do not require Mcp-Session-Id (for cores without a header hook)",
    )
    args = parser.parse_args()
    REQUIRE_SESSION = not args.no_session

    server = ThreadingHTTPServer((args.host, args.port), Handler)
    port = server.server_address[1]
    print(f"MOCK_MCP_HTTP_PORT={port}", flush=True)
    try:
        server.serve_forever(poll_interval=0.1)
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
