#!/usr/bin/env python3
"""Build the pinned desktop JSON development extension for workbench acceptance."""

import argparse
import io
import json
from pathlib import Path, PurePosixPath
import subprocess
import shutil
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


def build_extension(source, output, *, bundle=False):
    source = source.resolve(strict=True)
    output = output.resolve()
    if output.exists() or source == output or source in output.parents or output in source.parents:
        raise ValueError("Use a fresh output directory outside the source checkout")

    pin = json.loads(PIN.read_text())
    actual = subprocess.check_output(
        ["git", "-C", str(source), "rev-parse", "--show-toplevel"], text=True
    ).strip()
    if Path(actual).resolve() != source:
        raise ValueError("--source must be the Code-OSS checkout root")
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
    manifests = []
    for component, source_name, target_name, module_format in (
        ("client", "jsonClientMain.ts", "jsonClientMain.js", "cjs"),
        ("server", "jsonServerNodeMain.ts", "jsonServerMain.js", "esm"),
    ):
        directory = Path(component)
        metafile = output / f"{component}-bundle.json"
        options = ["--packages=external"]
        if bundle:
            options = ["--external:vscode", f"--metafile={metafile}"]
            if module_format == "esm":
                options.append(
                    "--banner:js=import { createRequire } from 'node:module'; "
                    "const require = createRequire(import.meta.url);"
                )
        subprocess.run(
            [
                "node",
                esbuild,
                directory / "src/node" / source_name,
                "--bundle",
                "--platform=node",
                f"--format={module_format}",
                f"--outfile={directory / 'out/node' / target_name}",
                *options,
            ],
            cwd=extension,
            check=True,
        )
        if bundle:
            manifests.append(metafile)
    if bundle:
        write_notices(output, extension, manifests)
    return extension


def write_notices(output, extension, manifests):
    # esbuild's input graph records exactly which package sources entered the
    # bundles. Include full notices for those packages, excluding build tools.
    packages = {}
    modules = output / "extensions/node_modules"
    for manifest in manifests:
        inputs = json.loads(manifest.read_text())["inputs"]
        for name in inputs:
            path = (extension / name).resolve(strict=True)
            if path.is_relative_to(extension):
                continue
            if not path.is_relative_to(modules):
                raise ValueError(f"Unexpected extension bundle input: {name}")
            for package in path.parents:
                if package == modules:
                    raise ValueError(f"Missing package identity for {name}")
                metadata = package / "package.json"
                if metadata.is_file():
                    identity = json.loads(metadata.read_text())
                    if identity.get("name") and identity.get("version"):
                        packages[(identity["name"], identity["version"])] = package
                        break
    notices = []
    for (name, version), package in sorted(packages.items()):
        files = sorted(
            item
            for item in package.iterdir()
            if item.is_file()
            and item.name.lower().split(".")[0] in ("license", "copying", "notice")
        )
        if not files and (name, version) == ("@vscode/l10n", "0.0.18"):
            # This tarball omits LICENSE. Preserve it from the pinned upstream
            # l10n/v0.0.18 tag at fc7e3d79ddb91a2cc24a9730aad912026a43dbf2.
            files = [Path(__file__).with_name("licenses") / "vscode-l10n.LICENSE"]
        if not files:
            raise ValueError(f"Missing bundled license notice: {name}@{version}")
        notices.append(f"{name}@{version}\n")
        notices.extend(item.read_text(encoding="utf-8").strip() + "\n" for item in files)
    (extension / "ThirdPartyNotices.txt").write_text("\n".join(notices), encoding="utf-8")
    shutil.copyfile(output / "LICENSE.txt", extension / "LICENSE.txt")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path, help="Pinned Code-OSS Git checkout")
    parser.add_argument("--output", required=True, type=Path, help="Fresh development workspace")
    parser.add_argument(
        "--bundle", action="store_true", help="Bundle runtime packages and collect notices"
    )
    args = parser.parse_args()
    extension = build_extension(args.source, args.output, bundle=args.bundle)
    print(f"Prepared pinned Code-OSS JSON extension at {extension}")


if __name__ == "__main__":
    main()
