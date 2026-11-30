#!/usr/bin/env python3
"""Compose native canvas defaults at the pinned actual painting and surface-clear seams."""

import argparse
import hashlib
from pathlib import Path

# Reviewed 9803f2d5: animation/layout implementation moved to Rust; these
# canvas fallback seams and authored-background/opaque-canvas decisions remain native.
ROOT = Path(__file__).resolve().parents[1]
PREFIX = '#include "canvas/Canvas.h"\n'
# Reviewed 55a562cf: the new layout and child color-scheme inputs retain
# the authored-background blend and opaque child-canvas conditions. The
# composition changes only the native fallback base.
ENTRIES = {
    "Document.cpp": (
        "Libraries/LibWeb/DOM/Document.cpp",
        "83316cc59f2cd3f6d95f0961d45330d091edf54bb6251bc42da2da319f8ff4ff",
        "    return CSS::SystemColor::canvas(canvas_color_scheme(read)).blend(background_color(read));\n",
        "    return Firefly::Canvas::base(*this, CSS::SystemColor::canvas(canvas_color_scheme(read))).blend(background_color(read));\n",
    ),
    "PaintingRustBridge.cpp": (
        "Libraries/LibWeb/Painting/PaintingRustBridge.cpp",
        "1f3c005f30d50c1823c1aea9ee8cd1b70b4ff4e60cd99e44bc8878859b6eeb3d",
        "        inputs.canvas_color = CSS::SystemColor::canvas(color_scheme);\n",
        "        inputs.canvas_color = Firefly::Canvas::base(document, CSS::SystemColor::canvas(color_scheme));\n",
    ),
}


def adapt(source, seam, hook):
    if source.count(seam) != 1 or PREFIX in source or hook in source:
        raise ValueError("Review native canvas paint seam")
    return PREFIX + source.replace(seam, hook)


def prepare(output_directory, root=ROOT):
    outputs = {}
    for name, (relative, digest, seam, hook) in ENTRIES.items():
        path = root / "vendor/ladybird" / relative
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError("Review pinned native canvas seam: " + relative)
        original = path.read_text()
        output = adapt(original, seam, hook)
        assert output.removeprefix(PREFIX).replace(hook, seam) == original
        for invalid in ("", original.replace(seam, ""), original + seam, output):
            try:
                adapt(invalid, seam, hook)
            except ValueError:
                pass
            else:
                raise AssertionError("Missing/duplicate canvas paint seam accepted")
        outputs[name] = output
    output_directory.mkdir(parents=True, exist_ok=True)
    for name, output in outputs.items():
        path = output_directory / name
        if not path.exists() or path.read_text() != output:
            path.write_text(output)
    print("PASS native canvas fingerprints, byte preservation and missing/duplicate seam controls")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    prepare(args.output)


if __name__ == "__main__":
    main()
