#!/usr/bin/env python3
"""Verify the production picker IPC with a hidden native Qt dialog fixture."""

import _support
import argparse
import os
from pathlib import Path
import sys
import tempfile

from test_renderer import ROOT, run


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument(
        "--previous-probe",
        type=Path,
        help="write origin-private files with this build before reopening them with --probe",
    )
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="firefly-file-access-") as temporary:
        root = Path(temporary)
        profile = root / "profile"
        profile.mkdir()
        files = root / "files"
        files.mkdir()
        source = files / "selected.txt"
        source.write_text("original", encoding="utf-8")
        os.utime(source, (1_700_000_000, 1_700_000_000))
        target = files / "result.txt"
        os.environ.update(
            QT_QPA_PLATFORM="cocoa" if sys.platform == "darwin" else "xcb",
            ELYTRA_TEST_OPEN_FILE=str(source),
            ELYTRA_TEST_OPEN_DIRECTORY=str(files),
            ELYTRA_TEST_PROFILE=str(profile),
            ELYTRA_TEST_SAVE_FILE=str(target),
        )
        fixture = ROOT / "firefly/tests/file-picker/access.mjs"
        port_file = root / "origin-port"
        if args.previous_probe:
            os.environ["ELYTRA_TEST_RECORD_PORT"] = str(port_file)
        baseline = args.previous_probe or args.probe
        result = run(baseline.resolve(), fixture)
        if result.returncode or "PASS File System Access WebIDL" not in result.stdout:
            raise SystemExit(f"{result.stdout}\n{result.stderr}")
        if target.read_bytes() != b"hello Elytra":
            raise SystemExit("Unexpected on-disk result")
        if any((profile / "data" / "ElytraOriginFiles").glob(".session-*")):
            raise SystemExit("Temporary partition data survived clean desktop shutdown")
        print(result.stdout.strip())
        if args.previous_probe:
            del os.environ["ELYTRA_TEST_RECORD_PORT"]
            os.environ["ELYTRA_TEST_RESTORE_PORT"] = port_file.read_text(encoding="ascii")
            restored = run(args.probe.resolve(), fixture)
            if (
                restored.returncode
                or "PASS File System Access profile restore" not in restored.stdout
            ):
                raise SystemExit(f"{restored.stdout}\n{restored.stderr}")
            print(restored.stdout.strip())


if __name__ == "__main__":
    main()
