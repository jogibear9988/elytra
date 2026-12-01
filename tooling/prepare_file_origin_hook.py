#!/usr/bin/env python3
"""Add native input provenance notification while preserving every other upstream byte."""

import argparse
import hashlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "vendor/ladybird/Libraries/LibWeb/HTML/HTMLInputElement.cpp"
# The layout classification moved out of HTMLInputElement before 2ac1a9e62.
EXPECTED = (
    "8fde2ffcefb8b155cc515893814d7fa8b9dd70d9284ff5f1aa806f46be4d5d6f",
    "02d84a384bd732c29e47fd9e950ceea05ebd4bcfb1351ecca6055ca8009e5fb3",
    "83967abda8906ba4e48541c259dfe5729805bd68b9b631202a4ae8c6f0cc7428",
    "32ac92a5527514e5b274bb64ca0fe59d7d12e4b6b90e3c9df45ed57ec60bbacf",
    "ab32c69282ce90830d88e1cfcd0ca67b7f84385a0fc160a038a68fa4b1cb6551",
    "aef9c4181c99f2c75198dae6509f510181f1160886ea575e1c29316df9a5fba9",
)
INCLUDE = '#include "files/Origins.h"\n#include <LibGC/Root.h>\n'
LIST = "    auto files = FileAPI::FileList::create();"
ROOTED = "\n    GC::Root file_origin_list { files };"
SEAM = "        files->add_file(file);"
HOOK = "        Firefly::FileOrigins::did_select(document(), selected_file, *file);\n"


def adapt(source):
    if (
        source.count(SEAM) != 1
        or source.count(LIST) != 1
        or "Firefly::FileOrigins" in source
        or INCLUDE in source
    ):
        raise ValueError("Review native selected-file creation seam")
    return INCLUDE + source.replace(LIST, LIST + ROOTED).replace(SEAM, HOOK + SEAM)


def prepare(output, input_source=SOURCE):
    original = input_source.read_bytes()
    if hashlib.sha256(original).hexdigest() not in EXPECTED:
        raise ValueError("Review owned file-origin adapter against updated upstream")
    source = original.decode()
    generated = adapt(source)
    assert (
        generated.removeprefix(INCLUDE).replace(HOOK + SEAM, SEAM).replace(LIST + ROOTED, LIST)
        == source
    )
    for changed in [source.replace(SEAM, ""), source.replace(LIST, ""), source + SEAM, generated]:
        try:
            adapt(changed)
        except ValueError:
            pass
        else:
            raise AssertionError("Drift/duplicate selected-file seam accepted")
    output.parent.mkdir(parents=True, exist_ok=True)
    if not output.exists() or output.read_text() != generated:
        output.write_text(generated)
    print("PASS native input File provenance seam, pin, exact byte preservation and drift refusal")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    prepare(args.output)


if __name__ == "__main__":
    main()
