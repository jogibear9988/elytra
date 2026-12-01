#!/usr/bin/env python3
"""Require actual AppContainer tokens, denied native I/O and broker-owned child lifetime.

This fixture uses a static native worker, not LibWeb. Renderer integration and
its complete resource and IPC policy remain separate required acceptance. A
pending socket needs independent OS evidence of AppContainer policy denial.
The worker and listener reports keep connection failure and attribution separate.
"""

import argparse
from contextlib import nullcontext
import ctypes as C
from ctypes import wintypes as W
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import time

from _windows_processes import WindowsProcesses
from _windows_sandbox_audit import failure_audit, query_loopback_record


def network_evidence(report, kernel, child, remote_port, exit_code, security_record=None):
    """Raw child results and independent exact-parent kernel evidence stay separate."""
    operation = report.pop("networkOperation")
    error = report.pop("networkError")
    status = report.pop("networkPolicyStatus")
    capability = report.pop("networkPolicyError")
    local_port = report.pop("networkLocalPort")
    denied = report.pop("networkDenied")
    assert type(local_port) is int and 0 <= local_port <= 65535, local_port
    assert kernel["retainedIdentity"] is True and kernel["pid"] == child["pid"], kernel
    assert kernel["birth"] == str(child["creationTicks"]), kernel
    events = kernel["events"]
    assert isinstance(events, list) and len(events) <= 8, kernel
    for event in events:
        assert event["type"] == "capability-drop", event
        assert type(event["localPort"]) is int and 1 <= event["localPort"] <= 65535, event
        assert event["remotePort"] == remote_port and event["capability"] in (0, 1, 2), event
        assert isinstance(event["filter"], str) and event["filter"].isdigit(), event
        assert int(event["filter"]) > 0, event
    if operation in ("WSASocket", "connect", "SO_ERROR") and error == 10013:
        assert denied is True and exit_code == 0, (report, exit_code)
        return "observed socket access denial"
    assert operation == "WSAPoll timeout" and error == 10060, (operation, error)
    # Successful connection / other socket errors cannot borrow unrelated WFP evidence.
    if status == 0 and capability in (1, 2, 3):
        assert denied is True and exit_code == 0, (report, exit_code)
        return "OS capability-policy diagnosis corroborates pending connection"
    # The child explicitly reports UNRESOLVED (exit 2, false), never fake denial.
    assert denied is False and exit_code == 2, (report, exit_code)
    assert local_port != 0, kernel
    if any(event["localPort"] == local_port for event in events):
        return "exact parent-observed WFP AppContainer capability drop"
    if security_record is not None:
        armed, exited = int(kernel["armed"]), int(kernel["exit"])
        assert child["creationTicks"] <= armed <= exited, kernel
        if security_record(local_port, remote_port, armed, exited):
            return "exact listener-side Security audit AppContainer loopback drop"
    raise AssertionError(kernel)


def line(process, timeout=20):
    """Bounded raw native pipe read; leave later report bytes for communicate()."""
    import msvcrt

    native = WindowsProcesses()
    peek = native.kernel.PeekNamedPipe
    peek.argtypes = [
        W.HANDLE,
        C.c_void_p,
        W.DWORD,
        C.POINTER(W.DWORD),
        C.POINTER(W.DWORD),
        C.POINTER(W.DWORD),
    ]
    peek.restype = W.BOOL
    pipe = msvcrt.get_osfhandle(process.stdout.fileno())
    result = bytearray()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        available = W.DWORD()
        if not peek(pipe, None, 0, None, C.byref(available), None):
            raise C.WinError(C.get_last_error())
        if available.value:
            value = os.read(process.stdout.fileno(), 1)
            if value == b"\n":
                return json.loads(result)
            result.extend(value)
            assert len(result) <= 4096, "sandbox control record exceeded budget"
            continue
        assert process.poll() is None, ("broker exited before readiness", process.returncode)
        time.sleep(0.01)
    raise AssertionError("native AppContainer broker readiness timeout")


def cleanup(profile):
    # Only the exact fresh profile reported by our owned fixture may be removed.
    assert re.fullmatch(r"elytra\.firefly\.sandbox\.[0-9a-f]{32}", profile), profile
    userenv = C.WinDLL("userenv", use_last_error=True)
    userenv.DeleteAppContainerProfile.argtypes = [W.LPCWSTR]
    userenv.DeleteAppContainerProfile.restype = W.LONG
    result = userenv.DeleteAppContainerProfile(profile)
    # The normal broker removes it already; missing paths are also explicit cleanup.
    assert result >= 0 or (result & 0xFFFFFFFF) in (0x80070002, 0x80070003, 0x80070490), result


def exercise(probe, artifacts, mode, audit=False, audit_security=False):
    native = WindowsProcesses()
    with tempfile.TemporaryDirectory(prefix="firefly-sandbox-") as directory:
        root = Path(directory).resolve()
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen()
            listener.settimeout(0.2)
            process = subprocess.Popen(
                [str(probe), str(root), str(listener.getsockname()[1]), mode]
                + (["--audit-capability-drop"] if audit and mode == "checks" else []),
                env={**os.environ, "FIREFLY_SANDBOX_SECRET": "must-not-enter-child"},
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            ready = None
            stdout, stderr = b"", b""
            try:
                ready = line(process)
                (artifacts / f"{mode}-launch.json").write_text(json.dumps(ready, indent=2) + "\n")
                assert ready["suspended"] is True and ready["pid"] != process.pid, ready
                assert ready["pid"] in native.children(process.pid), ready
                child = native.inspect(ready["pid"])
                expected = root / "resources ü" / "worker.exe"
                assert Path(child["image"]) == expected, child
                assert child["token"]["isAppContainer"] is True, child
                assert child["token"]["capabilityCount"] == 0, child
                assert child["token"]["integrityRid"] <= 0x1000 and child["inJob"], child
                (artifacts / f"{mode}-kernel.json").write_text(json.dumps(child, indent=2) + "\n")
                if mode != "suspended":
                    process.stdin.write(b"GO\n")
                    process.stdin.flush()
                if mode in ("hold", "suspended"):
                    if mode == "hold":
                        assert line(process) == {"running": ready["pid"]}
                    # Hold this exact native object across broker death; PID reuse
                    # cannot satisfy the kill-on-job-close assertion.
                    with native.handle(
                        native.kernel.OpenProcess(0x1000 | 0x100000, False, ready["pid"])
                    ) as handle:
                        assert native.alive(handle)
                        process.terminate()
                        stdout, stderr = process.communicate(timeout=10)
                        assert native.kernel.WaitForSingleObject(handle, 5000) == 0, (
                            "orphaned sandbox child"
                        )
                else:
                    stdout, stderr = process.communicate(timeout=20)
                    assert len(stdout) <= 65536, "Bounded native WFP report exceeded budget"
                    # Save owned scalar evidence before any acceptance assertion
                    # so a correctly red native run retains its causal evidence.
                    (artifacts / f"{mode}-report.json").write_bytes(stdout)
                    assert process.returncode in (0, 2) and not stderr, (
                        process.returncode,
                        stdout,
                        stderr,
                    )
                    envelope = json.loads(stdout)
                    assert envelope["childExit"] == process.returncode, envelope
                    observation = envelope["kernel"]["observation"]
                    assert isinstance(observation, dict), observation
                    print(
                        "Native WFP observation counters:",
                        json.dumps(observation, separators=(",", ":")),
                    )
                    diagnostics = envelope["kernel"]["diagnostics"]
                    assert isinstance(diagnostics, list) and len(diagnostics) <= 8, diagnostics
                    print(
                        "Native WFP scoped diagnostics:",
                        json.dumps(diagnostics, separators=(",", ":")),
                    )
                    report = envelope["worker"]
                    observe_security = None
                    if audit_security:
                        # Security event 5157 attributes the inbound block to this listener.
                        listener_pid = os.getpid()
                        with native.handle(
                            native.kernel.OpenProcess(0x1000, False, listener_pid)
                        ) as owner:
                            listener_image = native.image_name(owner, native=True)

                        def observe_security(source, destination, armed, exited):
                            record = query_loopback_record(
                                listener_pid, listener_image, source, destination, armed, exited
                            )
                            if record is not None:
                                (artifacts / "checks-security-loopback.json").write_text(
                                    json.dumps(record, indent=2) + "\n"
                                )
                            return record

                    evidence = network_evidence(
                        report,
                        envelope["kernel"],
                        child,
                        listener.getsockname()[1],
                        process.returncode,
                        observe_security,
                    )
                    print("PASS native network evidence:", evidence)
                    assert report == {
                        "allowedRead": True,
                        "privateReadDenied": True,
                        "writeDenied": True,
                        "handleIsolated": True,
                        "cleanEnvironment": True,
                        "childSpawnDenied": True,
                    }, report
                    assert (root / "private/secret.txt").read_text() == "PRIVATE_TEST_ONLY"
                    assert not (root / "resources ü/blocked.txt").exists()
                    try:
                        unexpected, _ = listener.accept()
                    except TimeoutError:
                        pass
                    else:
                        unexpected.close()
                        raise AssertionError(
                            "AppContainer unexpectedly connected to live loopback peer"
                        )
                print("PASS native AppContainer", mode, json.dumps(ready))
            finally:
                if process.poll() is None:
                    process.terminate()
                final_stdout, final_stderr = process.communicate(timeout=10)
                (artifacts / f"{mode}-stdout.log").write_bytes(final_stdout)
                (artifacts / f"{mode}-stderr.log").write_bytes(final_stderr)
                if final_stderr:
                    print(final_stderr[:4096].decode("utf-8", errors="replace"), file=sys.stderr)
                if ready is not None:
                    cleanup(ready["profile"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--artifacts-dir", type=Path, required=True)
    parser.add_argument(
        "--audit-capability-drop",
        action="store_true",
        help="Probe-only temporary WFP capability-drop logging keyword, restored and verified; hosted CI opt-in",
    )
    parser.add_argument(
        "--audit-security-loopback",
        action="store_true",
        help="Temporarily enable failure auditing for Security event 5157, restoring the prior mask",
    )
    args = parser.parse_args()
    if sys.platform != "win32":
        parser.error("Native Windows AppContainer acceptance is required")
    artifacts = args.artifacts_dir.resolve()
    artifacts.mkdir(parents=True, exist_ok=True)
    probe = args.probe.resolve(strict=True)
    controls = subprocess.run(
        [str(probe), "--network-evidence-controls"], capture_output=True, timeout=10, check=True
    )
    assert controls.stdout == b"PASS network evidence controls\n", controls
    assert controls.stderr == b"", controls
    # Verify the two broker-death paths even if this runner cannot attribute the
    # separate socket timeout to its AppContainer policy.
    exercise(probe, artifacts, "suspended")
    exercise(probe, artifacts, "hold")
    with failure_audit() if args.audit_security_loopback else nullcontext():
        exercise(
            probe, artifacts, "checks", args.audit_capability_drop, args.audit_security_loopback
        )
    print(
        "Component proof only; LibWeb renderer/IPC/resource integration and production containment remain unfinished"
    )


if __name__ == "__main__":
    main()
