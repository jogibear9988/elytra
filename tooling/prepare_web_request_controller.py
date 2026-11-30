#!/usr/bin/env python3
"""Compose private cancellation into the pinned Fetch controller without changing upstream."""

import argparse
import hashlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXPECTED = "164dd89dd68c32953671aa52ba1e192c836e681b9f15de6a829a66d9dc9f6379"
PREFIX = '#include "loading/web-request/Gate.h"\n'
SEAM = (
    "    m_started_fetch->fetch_executor->post(stop_command(state(), m_started_fetch->fetch_id));\n"
)
HOOK = "    Firefly::WebRequestGate::cancel(token());\n"


def adapt(source):
    if source.count(SEAM) != 1 or PREFIX in source or HOOK in source:
        raise ValueError("Review private Fetch cancellation seam")
    return PREFIX + source.replace(SEAM, SEAM + HOOK)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    path = ROOT / "vendor/ladybird/Libraries/LibWeb/Fetch/Infrastructure/FetchController.cpp"
    if hashlib.sha256(path.read_bytes()).hexdigest() != EXPECTED:
        raise SystemExit("Review pinned Fetch controller before updating Ladybird")
    source = path.read_text()
    output = adapt(source)
    assert output.removeprefix(PREFIX).replace(SEAM + HOOK, SEAM) == source
    for invalid in ("", source.replace(SEAM, ""), source + SEAM, output):
        try:
            adapt(invalid)
        except ValueError:
            pass
        else:
            raise AssertionError("Missing/duplicate cancellation seam accepted")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text() != output:
        args.output.write_text(output)
    print("PASS private Fetch cancellation fingerprint, byte preservation and drift controls")


if __name__ == "__main__":
    main()
