#!/usr/bin/env python3
"""Run the patched CSSOM View WPTs in the production Firefly renderer."""

import argparse
from pathlib import Path
from test_renderer import ROOT, run


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firefly", type=Path, required=True)
    parser.add_argument("--wpt-root", type=Path, required=True)
    args = parser.parse_args()
    result = run(
        args.firefly.resolve(strict=True),
        ROOT / "firefly/tests/renderer/cssom-view-wpt.mjs",
        args.wpt_root.resolve(strict=True),
    )
    expected = [
        "PASS CSSOM View getBoxQuads 001 (6 assertions)",
        "PASS CSSOM View getBoxQuads 002 (1 assertion)",
    ]
    reported = [line for line in result.stdout.splitlines() if line.startswith("PASS CSSOM View ")]
    if result.returncode or reported != expected:
        raise SystemExit(
            f"CSSOM View verification failed (exit {result.returncode})\n"
            f"{result.stdout}\n{result.stderr}"
        )
    print(*reported, sep="\n")


if __name__ == "__main__":
    main()
