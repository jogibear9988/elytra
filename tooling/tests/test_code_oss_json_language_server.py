#!/usr/bin/env python3
"""Compare the original Code-OSS JSON language server over actual Node and Mite stdio."""

import argparse
import json
import os
from pathlib import Path
from queue import Empty, Full, Queue
import shutil
import subprocess
import tempfile
from threading import Event, Thread
import time


class Connection:
    """Bounded, deadline-driven client for the external language server fixture."""

    def __init__(self, process):
        self.process = process
        self.unread = bytearray()
        self.output = Queue(maxsize=32)
        self.stopping = Event()
        self.reader = Thread(target=self.read_output, daemon=True)
        self.reader.start()

    def read_output(self):
        # Windows selectors cannot wait on subprocess pipes. A single blocking
        # reader feeds the same bounded queue and deadline logic on all hosts.
        while not self.stopping.is_set():
            try:
                chunk = os.read(self.process.stdout.fileno(), 4096)
            except OSError as error:
                chunk = error
            while not self.stopping.is_set():
                try:
                    self.output.put(chunk, timeout=0.1)
                    break
                except Full:
                    continue
            if not chunk or isinstance(chunk, OSError):
                return

    def close(self):
        self.stopping.set()
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait(timeout=10)
        self.reader.join(timeout=10)
        if self.reader.is_alive():
            raise RuntimeError("JSON server pipe reader did not stop after the child exited")

    def send(self, method, params=None, request_id=None):
        message = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            message["params"] = params
        if request_id is not None:
            message["id"] = request_id
        body = json.dumps(message).encode()
        self.process.stdin.write(f"Content-Length: {len(body)}\r\n\r\n".encode() + body)
        self.process.stdin.flush()

    def wait(self, predicate):
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            boundary = self.unread.find(b"\r\n\r\n")
            if boundary >= 0:
                headers = dict(
                    line.lower().split(b":", 1)
                    for line in bytes(self.unread[:boundary]).split(b"\r\n")
                )
                size = int(headers[b"content-length"])
                assert 0 < size <= 1024 * 1024, size
                start = boundary + 4
                if len(self.unread) >= start + size:
                    message = json.loads(self.unread[start : start + size])
                    del self.unread[: start + size]
                    if predicate(message):
                        return message
                    continue
            else:
                assert len(self.unread) <= 1024, "Oversized LSP response headers"
            try:
                chunk = self.output.get(timeout=max(0, deadline - time.monotonic()))
            except Empty:
                break
            if isinstance(chunk, OSError):
                raise chunk
            assert chunk, "Unexpected EOF from the JSON server"
            self.unread.extend(chunk)
        raise AssertionError("Timed out waiting for the JSON server")

    def response(self, request_id):
        message = self.wait(lambda row: row.get("id") == request_id)
        assert "result" in message, message
        return message["result"]

    def diagnostics(self, uri):
        return self.wait(
            lambda row: row.get("method") == "textDocument/publishDiagnostics"
            and row["params"]["uri"] == uri
        )["params"]["diagnostics"]


def exercise(binary, server, *, runtime_only=False):
    environment = dict(os.environ)
    environment.pop("ELECTRON_RUN_AS_NODE", None)
    if runtime_only:
        environment["ELECTRON_RUN_AS_NODE"] = "1"
    with (
        tempfile.TemporaryDirectory(prefix="elytra-json-server-") as directory,
        subprocess.Popen(
            [str(binary), str(server), "--stdio"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            env=environment,
        ) as process,
    ):
        connection = Connection(process)
        try:
            connection.send(
                "initialize", {"processId": None, "rootUri": None, "capabilities": {}}, 1
            )
            assert connection.response(1)["capabilities"]["documentSymbolProvider"]
            connection.send("initialized", {})
            uri = (Path(directory) / "document.json").as_uri()
            document = {"uri": uri, "languageId": "json", "version": 1, "text": '{"color": }'}
            connection.send("textDocument/didOpen", {"textDocument": document})
            malformed = connection.diagnostics(uri)
            assert any(item["severity"] == 1 for item in malformed), malformed
            connection.send(
                "textDocument/didChange",
                {
                    "textDocument": {"uri": uri, "version": 2},
                    "contentChanges": [{"text": '{"color":"blue","size":4}'}],
                },
            )
            assert connection.diagnostics(uri) == []
            connection.send("textDocument/documentSymbol", {"textDocument": {"uri": uri}}, 2)
            assert [item["name"] for item in connection.response(2)] == ["color", "size"]
            connection.send("shutdown", request_id=3)
            assert connection.response(3) is None
            connection.send("exit")
            assert process.wait(timeout=10) == 0
        finally:
            connection.close()
    print(f"PASS {Path(binary).name}: pinned JSON server diagnostics, symbols and clean shutdown")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", required=True, type=Path, help="Prepared JSON server entry")
    parser.add_argument("--mite", required=True, type=Path)
    parser.add_argument("--firefly", type=Path, help="Also test the Firefly runtime-only entry")
    parser.add_argument("--node", default=shutil.which("node"))
    args = parser.parse_args()
    if not args.node:
        parser.error("The Node reference executable is required")
    server = args.server.resolve(strict=True)
    exercise(args.node, server)
    exercise(args.mite.resolve(strict=True), server)
    if args.firefly:
        exercise(args.firefly.resolve(strict=True), server, runtime_only=True)


if __name__ == "__main__":
    main()
