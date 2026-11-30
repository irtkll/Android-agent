#!/usr/bin/env python3
"""OpenAI-compatible mock used for AndroidAgent stream-cut fault injection.

Mode is read from /tmp/agent_mock_mode on every request:
  ok      - normal complete response
  partial - first request emits a partial answer then closes the socket;
            following requests complete the answer
  retry   - first request closes before emitting any data; following
            requests answer normally
  reason  - first request emits a reasoning delta then closes; following
            requests continue reasoning and answer
  hang    - first request emits a content delta then keeps the socket open;
            use this to kill the App mid-stream and verify .partial recovery
  toolshot- first request asks the agent to call device_screenshot with
            attach=true; after the tool result it answers, letting tests check
            that the PNG is included as image_url in the next request
Counters reset whenever the mode changes.
"""
import json
import os
import socket
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MODE_FILE = "/tmp/agent_mock_mode"
LOG_FILE = "/tmp/agent_mock.log"
MODE = "ok"
COUNTS = {"partial": 0, "retry": 0, "reason": 0, "hang": 0}


def log(line):
    with open(LOG_FILE, "a", encoding="utf-8") as f:
        f.write(time.strftime("%H:%M:%S ") + line + "\n")
        f.flush()


def current_mode():
    global MODE
    try:
        with open(MODE_FILE, encoding="utf-8") as f:
            mode = f.read().strip() or "ok"
    except OSError:
        mode = "ok"
    if mode != MODE:
        MODE = mode
        COUNTS["partial"] = COUNTS["retry"] = 0
        log("mode=" + mode)
    return MODE


def chunk(text):
    payload = {
        "id": "mock-chunk",
        "object": "chat.completion.chunk",
        "created": int(time.time()),
        "model": "mock",
        "choices": [{"index": 0, "delta": {"content": text},
                     "finish_reason": None}],
    }
    return ("data: " + json.dumps(payload, ensure_ascii=False) + "\n\n").encode()


def reason_chunk(text):
    payload = {
        "id": "mock-reason",
        "object": "chat.completion.chunk",
        "created": int(time.time()),
        "model": "mock",
        "choices": [{"index": 0,
                     "delta": {"reasoning_content": text},
                     "finish_reason": None}],
    }
    return ("data: " + json.dumps(payload, ensure_ascii=False) + "\n\n").encode()


def finish_chunk(reason="stop"):
    payload = {
        "id": "mock-finish",
        "object": "chat.completion.chunk",
        "created": int(time.time()),
        "model": "mock",
        "choices": [{"index": 0, "delta": {}, "finish_reason": reason}],
    }
    return ("data: " + json.dumps(payload, ensure_ascii=False) + "\n\n").encode()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        log("http " + (fmt % args))

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0") or 0)
        body = self.rfile.read(length) if length else b""
        mode = current_mode()
        scenario = "ok"
        if mode in ("partial", "retry", "reason", "hang", "toolshot"):
            scenario = mode
        index = COUNTS[scenario] if scenario in COUNTS else 0
        if scenario in COUNTS:
            COUNTS[scenario] += 1
        log("request path=%s mode=%s index=%d images=%d bytes=%d" %
            (self.path, mode, index, body.count(b'"image_url"'), len(body)))

        if scenario == "retry" and index == 0:
            # Close before any response bytes: AG_ERR_IO on the client.
            self.close_connection = True
            self.connection.shutdown(socket.SHUT_RDWR)
            self.connection.close()
            return

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "close")
        self.end_headers()

        if scenario == "toolshot":
            try:
                request = (json.loads(body.decode("utf-8", "ignore"))
                           if body else {})
            except Exception:
                request = {}
            messages = request.get("messages", []) if isinstance(request, dict) else []
            has_tool = any(m.get("role") == "tool" for m in messages
                           if isinstance(m, dict))
            if not has_tool:
                payload = {
                    "id": "mock-tool",
                    "object": "chat.completion.chunk",
                    "created": int(time.time()),
                    "model": "mock",
                    "choices": [{
                        "index": 0,
                        "delta": {"tool_calls": [{
                            "index": 0,
                            "id": "call_mock_shot",
                            "type": "function",
                            "function": {
                                "name": "device_screenshot",
                                "arguments": "{\"attach\":true}",
                            },
                        }]},
                        "finish_reason": None,
                    }],
                }
                self.wfile.write(
                    ("data: " + json.dumps(payload, ensure_ascii=False) +
                     "\n\n").encode())
                self.wfile.write(finish_chunk("tool_calls"))
                self.wfile.write(b"data: [DONE]\n\n")
                self.wfile.flush()
                self.close_connection = True
                return

        if scenario == "hang" and index == 0:
            self.wfile.write(chunk("崩溃前已生成，"))
            self.wfile.flush()
            log("hang: holding connection open for 30s")
            time.sleep(30)
            return

        if scenario == "partial" and index == 0:
            self.wfile.write(chunk("前半段，"))
            self.wfile.flush()
            log("partial: closing after 4 chars")
            self.close_connection = True
            self.connection.shutdown(socket.SHUT_RDWR)
            self.connection.close()
            return

        if scenario == "reason" and index == 0:
            self.wfile.write(reason_chunk("思考到一半…"))
            self.wfile.flush()
            log("reason: closing after partial reasoning")
            self.close_connection = True
            self.connection.shutdown(socket.SHUT_RDWR)
            self.connection.close()
            return

        if scenario == "partial":
            text = "后半段。"
        elif scenario == "retry":
            text = "重试成功。"
        elif scenario == "reason":
            self.wfile.write(reason_chunk("继续思考。"))
            text = "答案。"
        elif scenario == "toolshot":
            text = "截图已收到。"
        else:
            text = "正常回复。"
        self.wfile.write(chunk(text))
        self.wfile.write(finish_chunk())
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()
        self.close_connection = True


def main():
    open(LOG_FILE, "w").close()
    if not os.path.exists(MODE_FILE):
        with open(MODE_FILE, "w", encoding="utf-8") as f:
            f.write("ok")
    server = ThreadingHTTPServer(("0.0.0.0", 18080), Handler)
    server.daemon_threads = True
    log("listening 0.0.0.0:18080")
    server.serve_forever()


if __name__ == "__main__":
    main()
