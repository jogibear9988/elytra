#!/usr/bin/env python3
"""Keep WebSocket handshakes under session policy while they bypass Fetch."""

import argparse
import hashlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXPECTED = "23ec720b2c4f641b9666171a8aa27dd56e02e36b29c9b191a1514095cc8e3d95"
PREFIX = '#include "loading/web-request/Gate.h"\n'
ESTABLISH = "ErrorOr<void> WebSocket::establish_web_socket_connection(URL::URL const& url_record, Vector<Utf16String> const& protocols, HTML::EnvironmentSettingsObject& client)\n{\n"
CONNECT = "ErrorOr<void> WebSocket::connect(NonnullRefPtr<Fetch::Infrastructure::Request> const& request, Vector<Utf16String> const& protocols, HTML::EnvironmentSettingsObject& client, NonnullRefPtr<LoaderConfigSnapshot const> const& loader_config)\n{\n"
REFUSE = """    auto firefly_policy = Firefly::WebRequestGate::policy();
    if (firefly_policy.before || firefly_policy.headers)
        return Error::from_string_literal("WebSocket interception by webRequest is unsupported");

"""
HOOKS = (
    (ESTABLISH, "    // The upstream opening handshake still bypasses Fetch.\n" + REFUSE),
    (
        CONNECT,
        "    // An asynchronous HSTS lookup may have yielded while policy changed.\n" + REFUSE,
    ),
)


def adapt(original):
    if PREFIX in original or REFUSE in original:
        raise ValueError("Repeated native WebSocket containment composition")
    output = original
    for seam, hook in HOOKS:
        if original.count(seam) != 1:
            raise ValueError("Review native WebSocket policy admission and connection seams")
        output = output.replace(seam, seam + hook, 1)
    output = PREFIX + output
    restored = output.removeprefix(PREFIX)
    for seam, hook in HOOKS:
        if restored.count(seam + hook) != 1:
            raise ValueError("Ambiguous native WebSocket containment")
        restored = restored.replace(seam + hook, seam, 1)
    if restored != original:
        raise ValueError("WebSocket containment changed unrelated upstream bytes")
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    source = ROOT / "vendor/ladybird/Libraries/LibWeb/WebSockets/WebSocket.cpp"
    if hashlib.sha256(source.read_bytes()).hexdigest() != EXPECTED:
        raise SystemExit("Review WebSocket containment before updating Ladybird")
    original = source.read_text()
    output = adapt(original)
    invalid_sources = [output]
    for seam, _ in HOOKS:
        invalid_sources.extend((original.replace(seam, ""), original + seam))
    for invalid in invalid_sources:
        try:
            adapt(invalid)
        except ValueError:
            pass
        else:
            raise AssertionError("Missing or duplicate WebSocket policy check accepted")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text() != output:
        args.output.write_text(output)
    print("PASS WebSocket policy admission, connection recheck, source pin and exact reversal")


if __name__ == "__main__":
    main()
