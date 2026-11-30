#!/usr/bin/env python3
"""Use real session identity for browser-wide event dispatch."""

import argparse
import hashlib
from pathlib import Path
from prepare_file_read_scope import compose as scope_compose

ROOT = Path(__file__).resolve().parents[1]
SOURCES = {
    "CookieJar.cpp": (
        "25de3179901d40815f88ae0cf2adb23c07ae58a981743707f31fcab229c68246",
        (
            (
                "        if (view.is_private() != m_is_private)",
                "        if (view.is_private() != m_is_private || !view.session().cookie_jar || &view.session().cookie_jar->m_transient_storage != this)",
            ),
        ),
    ),
    "NotificationManager.cpp": (
        "af728982f21cda9d14de79b4cd2ef26b25e1ffc44883d8094e2f19634c7584d8",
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
        "58eb107e737b02f9b9b90d5f51e3b6c61ceb1aa97b0844217dcb561969642ec9",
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
        if name == "WorkerAgentManager.cpp":
            result = scope_compose(name, result)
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
