#!/usr/bin/env python3
"""Exercise the sealed launcher policy and original Code-OSS package on native Windows."""

import _support
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from build_code_oss import ENTRY

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", type=Path, required=True)
    args = parser.parse_args()
    pinned = ROOT / "vendor/deviceid"
    files = json.loads((pinned / "manifest.json").read_text())["files"]
    installed = ROOT / "tooling/npm-fixtures/node_modules"
    with tempfile.TemporaryDirectory(prefix="device ID Grüße # ") as directory:
        root = Path(directory).resolve()
        modules = root / "node_modules"
        package = modules / "@vscode/deviceid"
        shutil.copytree(pinned, package)
        for dependency in ["fs-extra", "graceful-fs", "jsonfile", "universalify", "uuid"]:
            shutil.copytree(installed / dependency, modules / dependency)

        # A second storage loader uses the exact same request spelling as the
        # original package. Its physical .node fixture must reach normal refusal.
        (root / "src").mkdir()
        binary = root / "build/Release/windows.node"
        binary.parent.mkdir(parents=True)
        binary.write_bytes(b"fixture, not a dynamic library")
        (root / "src/decoy.cjs").write_text(
            "module.exports = require('../build/Release/windows.node');\n"
        )

        (root / "package.json").write_text('{"type":"module"}')
        launcher = root / "main.mjs"
        launcher.write_text(ENTRY, encoding="utf-8")
        shutil.copyfile(ROOT / "firefly/tests/code-oss/windows-device-id.mjs", root / "src/main.js")

        result = subprocess.run(
            [str(args.probe.resolve(strict=True)), str(launcher)],
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=30,
        )
        assert result.returncode == 0 and not result.stderr, result
        assert result.stdout.splitlines() == [
            "PASS original Code-OSS package, scoped native request and stored device ID",
            "PASS independent Windows registry readback after original Code-OSS package",
        ], result
        for relative, record in files.items():
            assert hashlib.sha256((package / relative).read_bytes()).hexdigest() == record["sha256"]
    print(result.stdout, end="")


if __name__ == "__main__":
    main()
