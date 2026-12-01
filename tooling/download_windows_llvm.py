#!/usr/bin/env python3
"""Download the hash-pinned LLVM installer used by the native Windows action."""

import argparse
from pathlib import Path

from prefetch_native_assets import install_release_asset, ReleaseAsset

LLVM = ReleaseAsset(
    "LLVM-22.1.8-win64.exe",
    "https://api.github.com/repos/llvm/llvm-project/releases/assets/449358962",
    455545840,
    "16e5709785fef73c854646241c4a92c5cd574318d1b33c63330dd7721903e55c",
    "sha256",
    direct="https://github.com/llvm/llvm-project/releases/download/llvmorg-22.1.8/LLVM-22.1.8-win64.exe",
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    install_release_asset(LLVM, args.destination, replace_existing=True)


if __name__ == "__main__":
    main()
