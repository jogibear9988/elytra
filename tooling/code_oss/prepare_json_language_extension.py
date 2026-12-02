#!/usr/bin/env python3
"""Build the pinned desktop JSON development extension for workbench acceptance."""

import argparse
import io
import json
from pathlib import Path, PurePosixPath
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[2]
PIN = Path(__file__).with_name("builtin-extensions-pin.json")
EXTENSION = Path("extensions/json-language-features")
INPUTS = [
    "package.json",
    "LICENSE.txt",
    "build/npm/pnpm/nativeBuildEnv.ts",
    "extensions/package.json",
    "extensions/pnpm-lock.yaml",
    "extensions/pnpm-workspace.yaml",
    "extensions/.pnpmfile.mjs",
    "extensions/tsconfig.base.json",
    EXTENSION.as_posix(),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path, help="Pinned Code-OSS Git checkout")
    parser.add_argument("--output", required=True, type=Path, help="Fresh development workspace")
    args = parser.parse_args()
    source = args.source.resolve(strict=True)
    output = args.output.resolve()
    if output.exists() or source == output or source in output.parents or output in source.parents:
        parser.error("Use a fresh output directory outside the source checkout")

    pin = json.loads(PIN.read_text())
    actual = subprocess.check_output(
        ["git", "-C", str(source), "rev-parse", "--show-toplevel"], text=True
    ).strip()
    if Path(actual).resolve() != source:
        parser.error("--source must be the Code-OSS checkout root")
    archive = subprocess.check_output(
        ["git", "-C", str(source), "archive", pin["revision"], "--", *INPUTS]
    )
    output.mkdir(parents=True, mode=0o700)
    # Copy only regular Git tree entries from the pinned commit. The user can
    # keep a dirty source checkout without changing the extension inputs.
    with tarfile.open(fileobj=io.BytesIO(archive)) as entries:
        for entry in entries:
            path = PurePosixPath(entry.name)
            if path.is_absolute() or ".." in path.parts or not (entry.isfile() or entry.isdir()):
                raise ValueError(f"Unexpected extension source archive entry: {entry.name}")
            entries.extract(entry, output)

    pnpm = ROOT / "tooling/code_oss/node_modules/pnpm/bin/pnpm.mjs"
    subprocess.run(
        [
            "node",
            pnpm,
            "--dir",
            output / "extensions",
            "install",
            "--prod",
            "--ignore-scripts",
            "--frozen-lockfile",
            "--filter",
            "json-language-features",
            "--filter",
            "vscode-json-languageserver",
        ],
        check=True,
    )
    esbuild = ROOT / "tooling/runtime-js/node_modules/esbuild/bin/esbuild"
    extension = output / EXTENSION
    for component, source_name, target_name, module_format in (
        ("client", "jsonClientMain.ts", "jsonClientMain.js", "cjs"),
        ("server", "jsonServerNodeMain.ts", "jsonServerMain.js", "esm"),
    ):
        directory = extension / component
        subprocess.run(
            [
                "node",
                esbuild,
                directory / "src/node" / source_name,
                "--bundle",
                "--packages=external",
                "--platform=node",
                f"--format={module_format}",
                f"--outfile={directory / 'out/node' / target_name}",
            ],
            check=True,
        )
    print(f"Prepared pinned Code-OSS JSON development extension at {extension}")


if __name__ == "__main__":
    main()
