#!/usr/bin/env python3
"""Check the built Designer server and actual native renderer editing workflow."""

import _support  # Shared build-helper import path for standalone test CLIs.

import argparse
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import tempfile
import time
import urllib.error
import urllib.request
from designer_shell import verify_designer_shell

ROOT = Path(__file__).resolve().parents[2]


def stop(process):
    if os.name != "nt":
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    elif process.poll() is None:
        process.kill()
    process.communicate()


def request(url, method="GET"):
    try:
        with urllib.request.urlopen(
            urllib.request.Request(url, method=method), timeout=10
        ) as response:
            return response.status, response.headers, response.read()
    except urllib.error.HTTPError as error:
        return error.code, error.headers, error.read()


def ready_url(process, log):
    """Wait for the loopback address without depending on pipe selection on Windows."""
    deadline = time.monotonic() + 15
    with log.open("rb") as output:
        while time.monotonic() < deadline and process.poll() is None:
            output.seek(0)
            line = output.readline(4096)
            if line.endswith(b"\n") or len(line) == 4096:
                url = line.rstrip(b"\r\n").decode("utf-8", errors="replace")
                if re.fullmatch(r"http://127\.0\.0\.1:[1-9][0-9]{0,4}/", url):
                    return url
                raise RuntimeError(f"Unexpected Designer startup output: {url}")
            time.sleep(0.05)
        output.seek(0)
        evidence = output.read(4096).decode("utf-8", errors="replace")
    raise RuntimeError(f"Designer server did not become ready, exit={process.poll()}: {evidence}")


def check_server(url, entry, metadata):
    code, headers, body = request(url)
    assert (
        code == 200
        and b"node-projects-app-shell" in body
        and headers["Content-Type"].startswith("text/html")
    ), (code, headers)
    code, headers, body = request(url, "HEAD")
    assert code == 200 and not body and int(headers["Content-Length"]) > 0, (
        code,
        headers,
        body,
    )
    for file, content_type in [
        (entry, "text/javascript"),
        ("assets/theme.js", "text/javascript"),
        ("node_modules/monaco-editor/esm/vs/editor/editor.worker.js", "text/javascript"),
        ("manifest.json", "application/json"),
        ("dist/elements-demo.json", "application/json"),
    ]:
        code, headers, body = request(url + file)
        assert code == 200 and headers["Content-Type"].startswith(content_type) and body, (
            file,
            code,
            headers,
        )
    for path, status in [
        (".git/config", 400),
        ("%00", 400),
        ("%5c..%5cmain.mjs", 400),
        ("%zz", 400),
        ("missing-file", 404),
        ("main.mjs", 404),
        ("__firefly_smoke.js", 404),
        ("__firefly_window/maximize", 404),
    ]:
        code, _, _ = request(url + path)
        assert code == status, (path, code, status)
    if metadata.get("webAssets") == "bundled":
        for asset in [
            "node_modules/date-fns/endOfWeek/index.js.flow",
            "node_modules/date-fns/locale/en-US/snapshot.md",
            "node_modules/date-fns/esm/locale/en-US/snapshot.md",
        ]:
            code, _, _ = request(url + asset)
            assert code == 404, (asset, code)
    code, _, _ = request(url, "POST")
    assert code == 405, code
    print(
        "PASS pinned Designer assets, JS/worker MIME, HEAD, missing files, path rejection and read-only production server"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mite", required=True, type=Path)
    parser.add_argument("--app", required=True, type=Path)
    selection = parser.add_mutually_exclusive_group(required=True)
    selection.add_argument("--firefly", type=Path)
    selection.add_argument("--launcher", type=Path)
    selection.add_argument(
        "--server-only", action="store_true", help="Run the independent Mite HTTP acceptance"
    )
    args = parser.parse_args()
    app = args.app.resolve()
    verify_designer_shell(app, required=True)
    pin = json.loads((ROOT / "examples/web-component-designer/upstream.json").read_text())
    metadata = json.loads((app / "BUILD.json").read_text())
    assert metadata["upstream"] == pin, "Wrong demo source pin"
    entry = "bundle/app-shell.js" if metadata.get("webAssets") == "bundled" else "dist/appShell.js"
    with tempfile.TemporaryDirectory(prefix="elytra-designer-http-") as directory:
        log = Path(directory) / "server.log"
        errors = Path(directory) / "server-error.log"
        with log.open("wb") as output, errors.open("wb") as stderr:
            process = subprocess.Popen(
                [str(args.mite.resolve()), str(app / "main.mjs"), "--serve-only"],
                stdout=output,
                stderr=stderr,
                start_new_session=os.name != "nt",
            )
            try:
                check_server(ready_url(process, log), entry, metadata)
            except RuntimeError as error:
                with errors.open("rb") as diagnostics:
                    message = diagnostics.read(4096).decode("utf-8", errors="replace")
                raise RuntimeError(f"{error}\nDesigner server stderr: {message}") from error
            finally:
                stop(process)
    if args.server_only:
        return
    command = (
        [str(args.launcher.resolve()), "--smoke"]
        if args.launcher
        else [str(args.firefly.resolve()), str(app / "main.mjs"), "--smoke"]
    )
    process = subprocess.Popen(
        command,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        start_new_session=os.name != "nt",
    )
    try:
        stdout, stderr = process.communicate(timeout=65)
        (ROOT / "build/designer-last-ui.log").write_text(stdout + "\nSTDERR:\n" + stderr)
        assert (
            process.returncode == 0
            and "DESIGNER_DOCUMENT_LOADED" in stdout
            and "DESIGNER_UI_EDIT_MONACO_ISOLATION_OK" in stdout
            and "DESIGNER_WINDOW_CONTROLS_OK" in stdout
            and "DESIGNER_HTML_CLOSE_OK" in stdout
            and "DESIGNER_NATIVE_MINIMIZE_OK" in stdout
        ), (process.returncode, stdout, stderr)
        print(
            "PASS actual Firefly/Ladybird app boot, document edit/round-trip, Monaco, actual HTML window controls and absent Node privileges"
        )
    finally:
        stop(process)


if __name__ == "__main__":
    main()
