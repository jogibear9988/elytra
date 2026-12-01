#!/usr/bin/env python3
"""Prepare the pinned native dependency manager; no global packages are installed."""

import argparse
from pathlib import Path
import os
import subprocess
from check_upstream import check
from prefetch_native_assets import prefetch

ROOT = Path(__file__).resolve().parents[1]
VCPKG_REVISION = "944dee83774536dd280cf459f41989584b9ef86a"


def run(*args, cwd=ROOT):
    subprocess.run(list(map(str, args)), cwd=cwd, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--prefetch-renderer-assets",
        action="store_true",
        help="Preseed verified renderer dependency archives for CI",
    )
    args = parser.parse_args()
    run("git", "submodule", "update", "--init", "--recursive")
    check(ROOT)
    vcpkg = ROOT / "build/vcpkg"
    vcpkg.parent.mkdir(exist_ok=True)
    if not vcpkg.exists():
        run("git", "clone", "--no-checkout", "https://github.com/microsoft/vcpkg.git", vcpkg)
    shallow = subprocess.check_output(
        ["git", "rev-parse", "--is-shallow-repository"], cwd=vcpkg, text=True
    ).strip()
    if shallow == "true":
        run("git", "fetch", "--unshallow", "origin", cwd=vcpkg)
    run("git", "fetch", "origin", VCPKG_REVISION, cwd=vcpkg)
    run("git", "checkout", "--detach", VCPKG_REVISION, cwd=vcpkg)
    if os.name == "nt":
        run("cmd", "/c", vcpkg / "bootstrap-vcpkg.bat", "-disableMetrics")
    else:
        run(vcpkg / "bootstrap-vcpkg.sh", "-disableMetrics")
    if args.prefetch_renderer_assets:
        prefetch(ROOT, vcpkg)
    print("Dependencies pinned. Configure using the README build commands.")


if __name__ == "__main__":
    main()
