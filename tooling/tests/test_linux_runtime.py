#!/usr/bin/env python3
"""Require an actual Mite-driven X11 app and independently inspect its live renderer sandbox."""

import _support

import argparse
import http.server
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading

from test_renderer import ROOT, environment, linux_security, stop
from _x11 import managed_window_manager
from _x11_screen import native_layout, compare_snapshot
from _linux_package import packaged_app, mapped_elfs


def stage(destination):
    """Bundle the authored ESM preload; native execution uses the actual supported payload."""
    destination.mkdir(parents=True, exist_ok=False)
    source = ROOT / "firefly/tests/linux-runtime"
    for file in source.iterdir():
        shutil.copy2(file, destination / file.name)
    subprocess.run(
        [
            "node",
            str(ROOT / "tooling/bundle_preload.mjs"),
            str(source / "preload.mjs"),
            str(destination / "preload.cjs"),
        ],
        check=True,
    )
    for file in destination.glob("*.mjs"):
        subprocess.run(["node", "--check", str(file)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firefly", type=Path)
    parser.add_argument("--check-guard", action="store_true")
    parser.add_argument(
        "--package", action="store_true", help="Stage/archive/extract and run a real native package"
    )
    parser.add_argument("--mite-build", type=Path)
    parser.add_argument(
        "--stage-only", type=Path, help="Bundle/check fixture sources without a GUI"
    )
    parser.add_argument(
        "--artifacts-dir", type=Path, default=ROOT / "build/linux-runtime-artifacts"
    )
    args = parser.parse_args()
    if args.stage_only:
        stage(args.stage_only.resolve())
        print("PASS staged modern Linux runtime fixture; no native runtime execution claimed")
        return
    if sys.platform != "linux" or not args.firefly or not args.firefly.is_file():
        parser.error("Build the native Linux Firefly executable before running this gate")
    binary = args.firefly.resolve()
    source_build = binary.parent.parent
    forbidden_roots = []
    launch = None
    if args.check_guard:
        base = {key: value for key, value in os.environ.items() if key != "DISPLAY"}
        help_result = subprocess.run(
            [str(binary), "--help"], env=base, capture_output=True, text=True, timeout=10
        )
        assert help_result.returncode == 0 and "Usage: firefly" in help_result.stdout, help_result
        for env in [
            {**base, "QT_QPA_PLATFORM": "xcb"},
            {**base, "QT_QPA_PLATFORM": "wayland", "DISPLAY": ":unreachable"},
        ]:
            result = subprocess.run(
                [str(binary), "unused-main.mjs"],
                env=env,
                capture_output=True,
                text=True,
                timeout=10,
            )
            assert result.returncode == 1 and "requires QT_QPA_PLATFORM=xcb" in result.stderr, (
                result
            )
        print(
            "PASS actual Linux Firefly startup refuses missing display/Wayland before GUI initialization"
        )
        return
    if (
        os.environ.get("QT_QPA_PLATFORM") != "xcb"
        or not os.environ.get("DISPLAY")
        or os.environ.get("FIREFLY_TEST_ISOLATED_X11") != "1"
    ):
        parser.error("Use a dedicated Xvfb display with explicit isolated-X11 opt-in")
    artifacts = args.artifacts_dir.resolve()
    artifacts.mkdir(parents=True, exist_ok=True)
    failures = []
    observations = []
    process = None

    class Control(http.server.BaseHTTPRequestHandler):
        def do_POST(self):
            try:
                length = int(self.headers.get("Content-Length", "0"))
                assert self.path == "/" and 0 < length <= 4096, "invalid control request"
                value = json.loads(self.rfile.read(length))
                assert process is not None and process.poll() is None, "main process is not live"
                pid = value["renderer"]
                assert type(pid) is int and pid > 0 and pid != process.pid, value
                renderer = linux_security(pid)
                parent = linux_security(process.pid)
                executable = (Path("/proc") / str(pid) / "exe").resolve(strict=True)
                owned_helper = (binary.parent.parent / "firefly-runtime/bin/ladybird-render").resolve(
                    strict=True
                )
                assert executable == owned_helper, (executable, owned_helper)
                assert renderer["PPid"] == process.pid, (renderer, process.pid)
                assert renderer["NoNewPrivs"] == 1 and renderer["Seccomp"] == 2, renderer
                assert renderer["Seccomp_filters"] > parent["Seccomp_filters"], (renderer, parent)
                compare_snapshot(
                    {"screens": value["screen"], "cursor": value["cursor"]},
                    native_layout(os.environ),
                    1,
                )
                assert value == {
                    "renderer": pid,
                    "ipc": 1,
                    "clipboard": True,
                    "screen": value["screen"],
                    "cursor": value["cursor"],
                    "explicitUnsupported": True,
                    "rendered": True,
                }, value
                mappings = {}
                if args.package:
                    main_executable = (Path("/proc") / str(process.pid) / "exe").resolve(
                        strict=True
                    )
                    assert main_executable == binary, (main_executable, binary)
                    mappings = {
                        "main": mapped_elfs(process.pid, forbidden_roots),
                        "renderer": mapped_elfs(pid, forbidden_roots),
                    }
                observations.append(
                    {
                        "app": value,
                        "renderer": renderer,
                        "main": parent,
                        "executable": str(executable),
                        "relocatedMain": str(binary),
                        "mappedElf": mappings,
                    }
                )
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b"VERIFIED")
            except Exception as error:
                failures.append(repr(error))
                self.send_response(500)
                self.end_headers()
                self.wfile.write(b"FAILED")

        def log_message(self, *args):
            pass

    with tempfile.TemporaryDirectory(prefix="firefly-linux-app-") as directory:
        temporary = Path(directory)
        app = temporary / "app"
        stage(app)
        if args.package:
            if not args.mite_build or not (args.mite_build / "bin/mite").is_file():
                parser.error("Package acceptance requires a separately built Mite CLI")
            root, _archive = packaged_app(
                source_build,
                args.mite_build.resolve(),
                app,
                temporary,
                artifacts,
                "firefly-runtime-acceptance",
            )
            binary = root / "bin/firefly"
            launch = root / "launch"
            forbidden_roots = [source_build.resolve(), args.mite_build.resolve()]
        else:
            # Exercise discovery after moving the executable and owned helper tree.
            # Dereference build-time service symlinks so the copied peers are real files.
            # This checks relocatable helper selection, not dependency-complete packaging.
            relocated = temporary / "relocated runtime ünicode"
            relocated_binary = relocated / "bin/firefly"
            relocated_binary.parent.mkdir(parents=True)
            shutil.copy2(binary, relocated_binary)
            shutil.copytree(
                binary.parent.parent / "firefly-runtime",
                relocated / "firefly-runtime",
                symlinks=False,
            )
            binary = relocated_binary
        runtime = temporary / "runtime"
        runtime.mkdir(mode=0o700)
        env = {
            **environment(directory),
            "XDG_RUNTIME_DIR": str(runtime),
            "QT_SCALE_FACTOR": "1",
            "QT_SCREEN_SCALE_FACTORS": "1",
        }
        with managed_window_manager(env, artifacts / "window-manager.log"):
            with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Control) as peer:
                peer.daemon_threads = True
                thread = threading.Thread(target=peer.serve_forever, daemon=True)
                thread.start()
                env["FIREFLY_RUNTIME_CONTROL_URL"] = f"http://127.0.0.1:{peer.server_port}/"
                process = subprocess.Popen(
                    [str(launch)] if launch else [str(binary), str(app / "main.mjs")],
                    env=env,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                    start_new_session=True,
                )
                try:
                    stdout, stderr = process.communicate(timeout=45)
                finally:
                    stop(process)
                    stdout, stderr = process.communicate(timeout=5)
                    (artifacts / "stdout.log").write_text(stdout)
                    (artifacts / "stderr.log").write_text(stderr)
                    (artifacts / "kernel.json").write_text(
                        json.dumps(observations, indent=2) + "\n"
                    )
                    peer.shutdown()
                    thread.join(timeout=5)
            assert process.returncode == 0 and not failures and len(observations) == 1, (
                process.returncode,
                failures,
                observations,
                stdout,
                stderr,
            )
            values = [json.loads(line) for line in stdout.splitlines() if line.startswith("{")]
            assert values == [observations[0]["app"]], (values, observations)
    print(
        "PASS relocated native Linux app lifecycle, HTTP/LibWeb/preload/IPC, clipboard and live kernel sandbox"
    )
    if args.package:
        print(
            "PASS actual stripped archive extraction, launcher, library closure and no SDK ELF mappings"
        )
    print(
        "Pending: theme, physical display/event acceptance, broader Electron/platform behavior and distribution coverage"
    )


if __name__ == "__main__":
    main()
