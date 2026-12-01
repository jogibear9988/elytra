#!/usr/bin/env python3
"""Compose exact-document permission gates without modifying pinned Ladybird files."""

import argparse
import hashlib
import textwrap
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
# The new page/client revisions add origin-private storage requests and release handling.
PINS = {
    "Permissions.cpp": (
        "Libraries/LibWeb/PermissionsAPI/Permissions.cpp",
        ("b531f887417678a639d5ab957a30e20e6623c4659835bbe2db4afdf90c03c3ad",),
    ),
    "WebContentPage.cpp": (
        "Libraries/LibWebView/WebContentPage.cpp",
        (
            "730ac5af07231c7882a02611ffc914e3d3953fb67eb878ae9f8a3a108e0eea1f",
            "1ae5381479a725c712cb425c076d77990ce7a01c24fed7ca4b76068c00a5dd24",
            "3228b7f35d586c7121a97ea1d1cb4e01957c11e71c4925d078f3e25648f8ff43",
            # Child-frame initialization now uses the replicated policy container.
            "d9f7b9194aea4b287dd11daae81c97497a9b26061df33bb4935bb8a585627833",
            "f53372aef162f83bdc0f7a95036ed08e9c815c5bb4beaab87e0ce2a8eaa90ad6",
        ),
    ),
    "WebContentClient.cpp": (
        "Libraries/LibWebView/WebContentClient.cpp",
        (
            "7441dd86d7919eba663d44a7a17e729907e2a22d4c03e62d7ad764a3fac74d4c",
            "06da9415ded964cd4c6c7cbb2111322b16a1a9276a1c290e04b5103aca73c6d1",
        ),
    ),
}


def changes(name, original):
    if name == "Permissions.cpp":
        return '#include "permissions/Hooks.h"\n', [
            (
                "    auto current_state = permission_state(name, settings);",
                "    auto current_state = Firefly::RendererPermissions::request_state(name, settings);",
            ),
            (
                "        if (settings->top_level_origin->is_opaque() && answer != Web::Permissions::EffectiveState::Prompt)",
                "        if (!Firefly::RendererPermissions::active() && settings->top_level_origin->is_opaque() && answer != Web::Permissions::EffectiveState::Prompt)",
            ),
            (
                "    // 5. Let key be the result of generating a permission key for descriptor with settings's top-level origin and settings's origin.\n",
                "    if (auto decision = Firefly::RendererPermissions::query(name, settings_object); decision.has_value())\n        return *decision;\n\n    // 5. Let key be the result of generating a permission key for descriptor with settings's top-level origin and settings's origin.\n",
            ),
        ]
    if name == "WebContentPage.cpp":
        start = "    if (!is_file) {\n        if (auto state = manager.effective_state(*permission_name, *top_level_origin);"
        end = "    // A page asks for notifications only from a gesture,"
        if original.count(start) != 1 or original.count(end) != 1:
            raise ValueError("Review permission manager request bypass seam")
        begin = original.index(start)
        finish = original.index(end, begin)
        cached = original[begin:finish]
        use = "    if (!permission_reaches_document(name, *document, *top_level_origin))\n        return false;\n"
        request = "    auto generation_when_asked = manager.decision_generation(*permission_name, *top_level_origin);\n"
        return '#include "native/permissions/Adapter.h"\n', [
            (
                cached,
                "    // Preserve ordinary browser decisions when no embedder owns this session.\n    if (!Firefly::Permissions::active()) {\n"
                + textwrap.indent(cached.rstrip(), "    ")
                + "\n    }\n\n",
            ),
            (
                use,
                use
                + "    if (Firefly::Permissions::active())\n        return name != Web::Permissions::PermissionName::Camera\n            && Firefly::Permissions::may_use(const_cast<WebContentPage&>(*this), document_id, name);\n",
            ),
            (
                "    if (*permission_name == Web::Permissions::PermissionName::Microphone && view().microphone_authorization() == MicrophoneAuthorization::Denied) {\n",
                "    if (*permission_name == Web::Permissions::PermissionName::Microphone && view().microphone_authorization() == MicrophoneAuthorization::Denied) {\n"
                + "        // Preserve OS denial without entering browser permission UI.\n        if (Firefly::Permissions::active()) {\n            deny();\n            return;\n        }\n",
            ),
            (
                request,
                "    if (Firefly::Permissions::active()) {\n        if (*permission_name == Web::Permissions::PermissionName::Camera) {\n            deny();\n            return;\n        }\n        Firefly::Permissions::dispatch_request(*this, request_id, document_id, *permission_name);\n        return;\n    }\n\n"
                + request,
            ),
        ]
    if name == "WebContentClient.cpp":
        seam = "bool WebContentClient::page_may_capture(WebContentPage const& page, Web::Permissions::PermissionName name, HashTable<String> const& file_grants) const\n{\n"
        return '#include "native/permissions/Hooks.h"\n', [
            (
                seam,
                seam
                + "    // Firefly does not yet broker audio or video capture grants.\n    if (Firefly::Permissions::active())\n        return false;\n",
            )
        ]
    raise ValueError("Unknown permission translation unit")


def adapt(name, original):
    prefix, replacements = changes(name, original)
    output = original
    for old, new in replacements:
        if old == new:
            raise ValueError(f"Permission seam replacement made no change in {name}")
        if output.count(old) != 1:
            raise ValueError(f"Review missing/ambiguous permission seam in {name}")
        output = output.replace(old, new)
    restored = output
    for old, new in reversed(replacements):
        restored = restored.replace(new, old)
    if restored != original:
        raise ValueError("Permission composition altered unrelated upstream bytes")
    return prefix + output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    planned = {}
    for name, (relative, digests) in PINS.items():
        source = (ROOT / "vendor/ladybird" / relative).read_bytes()
        if hashlib.sha256(source).hexdigest() not in digests:
            raise SystemExit(f"Review permission adapter after Ladybird update: {relative}")
        original = source.decode()
        output = adapt(name, original)
        prefix, replacements = changes(name, original)
        for old, _ in replacements:
            for invalid in (original.replace(old, ""), original + old):
                try:
                    adapt(name, invalid)
                except ValueError:
                    pass
                else:
                    raise AssertionError("Permission seam drift accepted")
        planned[name] = output
    args.output_dir.mkdir(parents=True, exist_ok=True)
    for name, output in planned.items():
        target = args.output_dir / name
        if not target.exists() or target.read_text() != output:
            target.write_text(output)
    print(
        "PASS permission source pins, query/request/use hooks, exact unrelated bytes and seam drift rejection"
    )


if __name__ == "__main__":
    main()
