#!/usr/bin/env python3
"""Check imported OPFS coverage and the current writable-stream contract."""

import _support
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from test_renderer import ROOT, environment, stop


REPORT = "OPFS_WPT_RESULT "
CONTRACT = "opfs-writable-contract.html"
KNOWN_FAILURES = {
    # Ladybird cannot yet start a service worker.
    "FileSystemBaseHandle-postMessage-MessagePort-workers.https.window.txt": {
        "Send and receive messages using a message port in a service worker.": (
            "getRegistration",
            "navigator.serviceWorker",
        ),
    },
    "FileSystemBaseHandle-postMessage-workers.https.window.txt": {
        "Send and receive messages using a service worker.": (
            "getRegistration",
            "navigator.serviceWorker",
        ),
    },
    "FileSystemWritableFileStream-write.https.any.txt": {
        # The current WHATWG write-a-chunk algorithm uses TypeError.
        "WriteParams: truncate missing size param": ("TypeError: Missing truncate size",),
        "WriteParams: write missing data param": ("TypeError: Missing file write data",),
        "WriteParams: seek missing position param": ("TypeError: Missing seek position",),
        # File snapshots keep their copied bytes after the source is removed.
        "write() with an invalid blob to an empty file should reject": (
            "assert_unreached: Should have rejected",
        ),
    },
    "FileSystemWritableFileStream.https.any.txt": {
        # This imported test passes obsolete arguments to createDirectory.
        "createWritable() can be called on two handles representing the same file": (
            "parent.getDirectoryHandle",
        ),
    },
}


def verify_reports(stdout, expected):
    processed = set()
    passed = 0
    known_count = 0
    for line in stdout.splitlines():
        if not line.startswith(REPORT):
            continue
        result = json.loads(line.removeprefix(REPORT))
        name = result["name"]
        if name in processed or name not in expected:
            raise RuntimeError(f"Unknown or repeated OPFS suite: {name}")
        processed.add(name)
        count = result["count"]
        if result["harness"] != 0 or count != result["expectedCount"] or count < 1:
            raise RuntimeError(f"OPFS harness/count mismatch: {result}")
        known = KNOWN_FAILURES.get(name, {})
        failures = result["failures"]
        if sorted(test for test, _ in failures) != sorted(known):
            raise RuntimeError(f"OPFS failure set changed: {result}")
        for test, message in failures:
            if not isinstance(message, str) or not all(token in message for token in known[test]):
                raise RuntimeError(f"OPFS failure reason changed: {name}: {test}: {message}")
        passed += count - len(failures)
        known_count += len(failures)
    if processed != expected:
        raise RuntimeError(f"Missing OPFS results: {sorted(expected - processed)}")
    return passed, known_count


def run(binary, wpt_root):
    fixture = ROOT / "firefly/tests/file-picker/opfs-wpt.mjs"
    expected = {
        file.name
        for file in (wpt_root / "expected/wpt-import/fs").glob("FileSystem*.txt")
        if file.is_file()
    }
    expected.update(("root-name.https.any.txt", CONTRACT))
    if not KNOWN_FAILURES.keys() <= expected:
        raise RuntimeError("The pinned OPFS inventory lost a suite with an outstanding case")

    with tempfile.TemporaryDirectory(
        prefix="ef-opfs.", dir="/tmp" if sys.platform == "darwin" else None
    ) as temporary:
        root = Path(temporary)
        profile = root / "profile"
        profile.mkdir()
        config = root / "config"
        config.mkdir()
        env = environment(str(config))
        env.update(
            QT_QPA_PLATFORM="cocoa" if sys.platform == "darwin" else "xcb",
            LIBGL_ALWAYS_SOFTWARE="1",
            ELYTRA_TEST_PROFILE=str(profile),
            ELYTRA_TEST_OPFS_WPT_ROOT=str(wpt_root),
        )
        process = subprocess.Popen(
            [binary, fixture],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
            start_new_session=True,
        )
        try:
            stdout, stderr = process.communicate(timeout=120)
            if process.returncode:
                raise RuntimeError(f"OPFS browser exited {process.returncode}\n{stdout}\n{stderr}")
            passed, known = verify_reports(stdout, expected)
        finally:
            stop(process)
            process.communicate()
    print(f"PASS {passed} OPFS cases across {len(expected)} suites ({known} known differences)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firefly", type=Path, required=True)
    parser.add_argument("--wpt-root", type=Path, required=True)
    args = parser.parse_args()
    run(args.firefly.resolve(strict=True), args.wpt_root.resolve(strict=True))
