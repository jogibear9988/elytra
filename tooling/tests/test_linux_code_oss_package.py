#!/usr/bin/env python3
"""Exercise the native Code-OSS workspace and JSON client from an extracted Linux archive."""

import _support

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from _linux_package import packaged_app
from _x11 import isolated_display, managed_window_manager
from native_package import elf
from test_renderer import ROOT

WORKFLOWS = {
    "workspace": ["--workspace-switch", "--workspace-reload", "--terminal", "--parent-liveness"],
    "json-language": ["--builtin-json-language"],
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--mite-build", type=Path, required=True)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument(
        "--artifacts-dir", type=Path, default=ROOT / "build/linux-code-oss-package-artifacts"
    )
    parser.add_argument("--output-dir", type=Path, default=ROOT / "build/linux-code-oss-packages")
    args = parser.parse_args()
    isolated_display(os.environ)
    output = args.output_dir.resolve()
    if output.exists():
        parser.error("Choose a fresh output directory for accepted candidate archives")
    artifacts = args.artifacts_dir.resolve()
    artifacts.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ef-linux-code-oss-") as directory:
        temporary = Path(directory)
        root, archive = packaged_app(
            args.build.resolve(strict=True),
            args.mite_build.resolve(strict=True),
            args.app.resolve(strict=True),
            temporary,
            artifacts,
            "code-oss",
            version=args.version,
            code_oss=True,
        )
        runtime = temporary / "runtime"
        runtime.mkdir(mode=0o700)
        environment = {**os.environ, "XDG_RUNTIME_DIR": str(runtime)}
        with managed_window_manager(environment, artifacts / "window-manager.log"):
            for name, options in WORKFLOWS.items():
                state = temporary / name
                command = [
                    sys.executable,
                    str(ROOT / "tooling/tests/test_code_oss_workbench.py"),
                    "--linux-package",
                    str(root),
                    "--state-directory",
                    str(state),
                    "--extension-format",
                    "commonjs",
                    "--startup-diagnostics",
                    "--timeout",
                    "180",
                    *options,
                ]
                with (artifacts / f"{name}-acceptance.log").open("w") as log:
                    result = subprocess.run(
                        command, env=environment, stdout=log, stderr=subprocess.STDOUT
                    )
                for report in ("run.log", "startup.json", "processes.json"):
                    file = state / report
                    if file.is_file():
                        shutil.copy2(file, artifacts / f"{name}-{report}")
                result.check_returncode()

        # Publish exactly the bytes used by both workflows after they pass.
        output.mkdir(parents=True)
        target = output / f"code-oss-{args.version}-linux-x64.tar.gz"
        shutil.copy2(archive, target)
        assert elf.digest(target) == elf.digest(archive), "Candidate changed during copy"
        Path(str(target) + ".sha256").write_text(elf.digest(target) + "  " + target.name + "\n")
        shutil.copy2(root / "BUILD.json", output / "BUILD.json")
    print("PASS extracted Linux Code-OSS archive, workspace workflows and bundled JSON client")


if __name__ == "__main__":
    main()
