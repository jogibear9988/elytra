#!/usr/bin/env python3
"""Compose native canvas defaults at the pinned actual painting and surface-clear seams."""

import argparse
import hashlib
from pathlib import Path

# Reviewed 9803f2d5: animation/layout implementation moved to Rust; these
# canvas fallback seams and authored-background/opaque-canvas decisions remain native.
ROOT = Path(__file__).resolve().parents[1]
PREFIX = '#include "canvas/Canvas.h"\n'
# The authored-background blend and opaque child-canvas conditions are unchanged
# in 676a261e5. Child documents inherit insecure-request settings from the
# replicated policy container, independently of the canvas background.
ENTRIES = {
    "Document.cpp": (
        "Libraries/LibWeb/DOM/Document.cpp",
        (
            "83316cc59f2cd3f6d95f0961d45330d091edf54bb6251bc42da2da319f8ff4ff",
            "3da49758a9cc0a925961c8d0f3bffc51478d7b850081bf6fc68256f86ca34540",
            "87d87fd053f752987833f1fdea535fd59312dc99a963d40e1d805a0acaf48453",
            "d07ab1c2a466aadc220ca3ce9630e3d515f34af1025625ae56aed60f83103879",
            "d21da2d757e523c63e2e3c7d78c6983f28e239e90b4ec5ca90a1497d374f53a7",
            # f6c21ce0a moves popover tracing and fullscreen popover cleanup to Rust.
            "fac630586671488cd2020ff0c603536556ab4e9fb3a4842b98568d18cad72b4a",
            # 931c0447d moves dialog tracing to the Rust document extras.
            "44d4b7bb85bd5febe8034abbaa3ca01050edf723a4b6d2195a2cc34b70b93bc8",
        ),
        "    return CSS::SystemColor::canvas(canvas_color_scheme(read)).blend(background_color(read));\n",
        "    return Firefly::Canvas::base(*this, CSS::SystemColor::canvas(canvas_color_scheme(read))).blend(background_color(read));\n",
    ),
    "PaintingRustBridge.cpp": (
        "Libraries/LibWeb/Painting/PaintingRustBridge.cpp",
        ("1f3c005f30d50c1823c1aea9ee8cd1b70b4ff4e60cd99e44bc8878859b6eeb3d",),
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
    for name, (relative, reviewed_digests, seam, hook) in ENTRIES.items():
        path = root / "vendor/ladybird" / relative
        if hashlib.sha256(path.read_bytes()).hexdigest() not in reviewed_digests:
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
