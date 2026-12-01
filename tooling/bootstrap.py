#!/usr/bin/env python3
"""Prepare the pinned native dependency manager; no global packages are installed."""

import argparse
from pathlib import Path
import os
import platform
import subprocess
from check_upstream import check
from prefetch_native_assets import ReleaseAsset, install_release_asset, prefetch

ROOT = Path(__file__).resolve().parents[1]
VCPKG_REVISION = "944dee83774536dd280cf459f41989584b9ef86a"
VCPKG_TOOL_TAG = "2026-10-29"
VCPKG_TOOL_RELEASE = f"https://github.com/microsoft/vcpkg-tool/releases/download/{VCPKG_TOOL_TAG}"
VCPKG_LINUX_X64 = ReleaseAsset(
    "vcpkg-glibc",
    "https://api.github.com/repos/microsoft/vcpkg-tool/releases/assets/690264152",
    8639624,
    "f51de3c3191c451c57eb4234322cc10515365c6dbe3e4968793e35cc64c6f101fe02bf52f3d2061e208c2a81dc629cf8b2beffb86b6eb3cae967c813787d611f",
    direct=f"{VCPKG_TOOL_RELEASE}/vcpkg-glibc",
)

VCPKG_WINDOWS_X64 = ReleaseAsset(
    "vcpkg.exe",
    "https://api.github.com/repos/microsoft/vcpkg-tool/releases/assets/690264732",
    6836024,
    "18a3ac319fc494fd5ecd795c74d3a1f327e5b7c335fb7d697b5e9e236990a4e6a5433a70fe48a88e8f267349b6d07946426e130c60a1a801dfaf089b3084d6c0",
    direct=f"{VCPKG_TOOL_RELEASE}/vcpkg.exe",
)


def run(*args, cwd=ROOT):
    subprocess.run(list(map(str, args)), cwd=cwd, check=True)


def bootstrap_vcpkg(vcpkg):
    system = platform.system()
    machine = platform.machine().lower()
    asset = None
    if system == "Linux" and machine == "x86_64" and platform.libc_ver()[0] == "glibc":
        asset = VCPKG_LINUX_X64
    if (
        system == "Windows"
        and machine in {"amd64", "x86_64"}
        and os.environ.get("PROCESSOR_ARCHITEW6432", "").lower() != "arm64"
    ):
        asset = VCPKG_WINDOWS_X64

    if asset is not None:
        metadata = dict(
            line.split("=", 1)
            for line in (vcpkg / "scripts/vcpkg-tool-metadata.txt").read_text().splitlines()
            if line.startswith("VCPKG_")
        )
        if metadata["VCPKG_TOOL_RELEASE_TAG"] == VCPKG_TOOL_TAG:
            if asset is VCPKG_LINUX_X64 and metadata["VCPKG_GLIBC_SHA"] != asset.checksum:
                raise ValueError("Pinned vcpkg Linux tool SHA-512 does not match its release")
            executable = vcpkg / ("vcpkg.exe" if system == "Windows" else "vcpkg")
            install_release_asset(
                asset, executable, executable=system == "Linux", replace_existing=True
            )
            run(executable, "version", "--disable-metrics", cwd=vcpkg)
            (vcpkg / "vcpkg.disable-metrics").touch()
            return

    if os.name == "nt":
        run("cmd", "/c", vcpkg / "bootstrap-vcpkg.bat", "-disableMetrics")
    else:
        run(vcpkg / "bootstrap-vcpkg.sh", "-disableMetrics")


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
    bootstrap_vcpkg(vcpkg)
    if args.prefetch_renderer_assets:
        prefetch(ROOT, vcpkg)
    print("Dependencies pinned. Configure using the README build commands.")


if __name__ == "__main__":
    main()
