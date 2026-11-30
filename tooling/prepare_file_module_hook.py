#!/usr/bin/env python3
"""Compose the owned local module predicate into the pinned Fetch engine."""

import argparse
import hashlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = "Libraries/LibFetch/Fetch/Fetching/Fetching.cpp"
DIGEST = "90a20e5f0c8f38640b54ef758687d99959d7414e919151a62167421171cbf326"
PREFIX = '#include "renderer-bridge/loading/FileModules.h"\n'
FONT_ADMISSION = "        || is_file_to_file_font_load\n"
MODULE_ADMISSION = "        || Firefly::FileModules::allows(*request)\n"


def compose(original):
    if original.count(FONT_ADMISSION) != 1 or PREFIX in original or MODULE_ADMISSION in original:
        raise ValueError("Review local file-module admission in the Fetch engine")

    selected = FONT_ADMISSION + MODULE_ADMISSION
    output = PREFIX + original.replace(FONT_ADMISSION, selected, 1)
    if (
        output.count(selected) != 1
        or output.removeprefix(PREFIX).replace(selected, FONT_ADMISSION) != original
    ):
        raise ValueError("Local module composition changed unrelated Fetch source")
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    data = (ROOT / "vendor/ladybird" / SOURCE).read_bytes()
    if hashlib.sha256(data).hexdigest() != DIGEST:
        raise SystemExit("Review local module admission after the Ladybird update")

    original = data.decode()
    output = compose(original)
    for invalid in (original + FONT_ADMISSION, original.replace(FONT_ADMISSION, ""), output):
        try:
            compose(invalid)
        except ValueError:
            pass
        else:
            raise AssertionError("Missing, duplicate or previously composed Fetch source accepted")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text() != output:
        args.output.write_text(output)
    print("PASS local file-module admission, source pin, exact reversal and drift refusal")


if __name__ == "__main__":
    main()
