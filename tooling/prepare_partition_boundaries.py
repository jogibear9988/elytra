#!/usr/bin/env python3
"""Use real session identity for browser-wide event dispatch."""

import argparse
import hashlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCES = {
    "CookieJar.cpp": (
        "652761a988c31be4afc2a64e7e78dbc198cf89db8e21cbcf9f3581808879088a",
        (
            (
                "        if (view.is_private() != m_is_private)",
                "        if (view.is_private() != m_is_private || !view.session().cookie_jar || &view.session().cookie_jar->m_transient_storage != this)",
            ),
        ),
    ),
    "NotificationManager.cpp": (
        "feefa7231cb14725d3287b67e9a1ce9ecb496a6e1062f0a4a4378a3a98c88af7",
        (
            (
                "    // Same origin and same tag take the place",
                """    auto same_session = [&page](Record const& existing) {
        return existing.page && &existing.page->client().session() == &page.client().session();
    };

    // Same origin and same tag take the place""",
            ),
            (
                "existing.is_private == record.is_private && existing.origin.is_same_origin(origin)",
                "same_session(existing) && existing.origin.is_same_origin(origin)",
                2,
            ),
            (
                "m_records[index].is_private == record.is_private",
                "same_session(m_records[index])",
            ),
        ),
    ),
    "WorkerAgentManager.cpp": (
        "3a2aa0951357a6f243db01e4052f69b3db0ae25323f499c7a125d185b80fca0b",
        (
            (
                "    auto source_storage_key = obtain_a_storage_key_for_non_storage_purposes(source_settings);",
                """    RefPtr<BrowsingSession> session;
    if (auto const* content = dynamic_cast<WebContentClient const*>(&source_connection))
        session = &content->session();
    else if (auto const* worker = dynamic_cast<WebWorkerClient const*>(&source_connection))
        session = worker->session();
    if (!session || session->is_private() != is_private)
        return;

    auto source_storage_key = obtain_a_storage_key_for_non_storage_purposes(source_settings);""",
            ),
            (
                "&client == &source_connection || client.is_private() != is_private",
                "&client == &source_connection || &client.session() != session.ptr()",
            ),
            (
                "&client != &source_connection && client.is_private() == is_private",
                "&client != &source_connection && client.session().ptr() == session.ptr()",
            ),
        ),
    ),
}


def prepare(output):
    for name, (digest, changes) in SOURCES.items():
        source = (ROOT / "vendor/ladybird/Libraries/LibWebView" / name).read_bytes()
        if hashlib.sha256(source).hexdigest() != digest:
            raise ValueError(f"Review the browser session boundary in {name}")
        original = source.decode()
        result = original
        for old, new, *occurrences in changes:
            if result.count(old) != (occurrences or [1])[0]:
                raise ValueError(f"Review the session dispatch seam in {name}")
            result = result.replace(old, new)
        restored = result
        for old, new, *_ in reversed(changes):
            restored = restored.replace(new, old)
        if restored != original:
            raise ValueError(f"Session isolation changed unrelated bytes in {name}")

        # The browser-facing definitions include complete session/page types here.
        includes = (
            "#include <LibWebView/BrowsingSession.h>\n#include <LibWebView/WebContentClient.h>\n"
        )
        target = output / name
        if not target.exists() or target.read_text() != includes + result:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(includes + result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        prepare(args.output)
    except ValueError as error:
        raise SystemExit(str(error)) from error
    print("PASS cookie, broadcast and notification session boundaries and source preservation")
