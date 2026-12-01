#!/usr/bin/env python3
"""Verify the production picker IPC with a hidden native Qt dialog fixture."""

import _support
import argparse
import os
from pathlib import Path
import sys
import tempfile

from test_renderer import ROOT, run


def prepare_trial(root):
    profile = root / "profile"
    profile.mkdir(parents=True)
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
    return profile, target


def check_trial(probe, fixture, profile, target, *, worker_wpt=False):
    result = run(probe.resolve(), fixture)
    if (
        result.returncode
        or "PASS File System Access WebIDL" not in result.stdout
        or (worker_wpt and " imported OPFS worker WPT cases" not in result.stdout)
    ):
        raise SystemExit(f"{probe}: {result.stdout}\n{result.stderr}")
    if target.read_bytes() != b"hello Elytra":
        raise SystemExit(f"{probe}: unexpected bytes in saved file")
    if any((profile / "data" / "ElytraOriginFiles").glob(".session-*")):
        raise SystemExit(f"{probe}: temporary partition data survived clean desktop shutdown")
    print(result.stdout.strip())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument(
        "--previous-probe",
        type=Path,
        help="write origin-private files with this build before reopening them with --probe",
    )
    parser.add_argument(
        "--check-direct-removal",
        action="store_true",
        help="require FileSystemHandle.remove() support from --probe",
    )
    parser.add_argument(
        "--check-private-move",
        action="store_true",
        help="require FileSystemHandle.move() in origin-private storage from --probe",
    )
    parser.add_argument(
        "--check-native-move",
        action="store_true",
        help="require FileSystemHandle.move() for picker-granted files and directories",
    )
    parser.add_argument(
        "--check-native-removal",
        action="store_true",
        help="require FileSystemHandle.remove() for picker-granted files and directories",
    )
    parser.add_argument(
        "--check-large-drop", action="store_true", help="require handle-only large drops"
    )
    parser.add_argument(
        "--check-null-write", action="store_true", help="require null stream chunks to be rejected"
    )
    parser.add_argument("--worker-wpt-root", type=Path, help="run the imported OPFS worker suite")
    args = parser.parse_args()
    fixture = ROOT / "firefly/tests/file-picker/access.mjs"
    with tempfile.TemporaryDirectory(prefix="firefly-file-access-") as temporary:
        root = Path(temporary)
        profile, target = prepare_trial(root / "current")
        if args.check_direct_removal:
            os.environ["ELYTRA_TEST_DIRECT_REMOVAL"] = "1"
        if args.check_private_move:
            os.environ["ELYTRA_TEST_PRIVATE_MOVE"] = "1"
        if args.check_native_move:
            os.environ["ELYTRA_TEST_NATIVE_MOVE"] = "1"
        if args.check_native_removal:
            os.environ["ELYTRA_TEST_NATIVE_REMOVAL"] = "1"
        if args.check_null_write:
            os.environ["ELYTRA_TEST_NULL_WRITE"] = "1"
        if args.check_large_drop:
            large_drop = root / "large-drop.bin"
            with large_drop.open("wb") as file:
                file.seek(17 * 1024 * 1024)
                file.write(b"tail")
            os.environ["ELYTRA_TEST_LARGE_DROP"] = str(large_drop)
        if args.worker_wpt_root:
            os.environ["ELYTRA_TEST_OPFS_WPT_ROOT"] = str(args.worker_wpt_root.resolve(strict=True))
        try:
            check_trial(args.probe, fixture, profile, target, worker_wpt=bool(args.worker_wpt_root))
        finally:
            os.environ.pop("ELYTRA_TEST_OPFS_WPT_ROOT", None)
            os.environ.pop("ELYTRA_TEST_DIRECT_REMOVAL", None)
            os.environ.pop("ELYTRA_TEST_PRIVATE_MOVE", None)
            os.environ.pop("ELYTRA_TEST_NATIVE_MOVE", None)
            os.environ.pop("ELYTRA_TEST_NATIVE_REMOVAL", None)
            os.environ.pop("ELYTRA_TEST_LARGE_DROP", None)
            os.environ.pop("ELYTRA_TEST_NULL_WRITE", None)
        if args.previous_probe:
            profile, target = prepare_trial(root / "previous")
            port_file = root / "origin-port"
            os.environ["ELYTRA_TEST_RECORD_PORT"] = str(port_file)
            check_trial(args.previous_probe, fixture, profile, target)
            del os.environ["ELYTRA_TEST_RECORD_PORT"]
            os.environ["ELYTRA_TEST_RESTORE_PORT"] = port_file.read_text(encoding="ascii")
            restored = run(args.probe.resolve(), fixture)
            if (
                restored.returncode
                or "PASS File System Access profile restore" not in restored.stdout
            ):
                raise SystemExit(f"{args.probe}: {restored.stdout}\n{restored.stderr}")
            print(restored.stdout.strip())


if __name__ == "__main__":
    main()
