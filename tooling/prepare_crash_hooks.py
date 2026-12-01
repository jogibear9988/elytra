#!/usr/bin/env python3
"""Compose browser-process policy into the pinned upstream application and crash sources."""

import argparse
import hashlib
import textwrap
from pathlib import Path

# Preserve upstream report names and retention, including cleanup for
# reports written before helper executables were renamed.
ROOT = Path(__file__).resolve().parents[1]
PREFIX = '#include "native/crash/Reporter.h"\n'
SESSION_PREFIX = '#include "native/session/Selection.h"\n'
FILE_SCOPE_PREFIX = '#include "native/protocol/files/ReadScope.h"\n'
# Keep site sidecars, retention and the owned-file/atomic-write paths intact.
FILES = {
    "CrashReportStore.cpp": (
        "324a536f3fc1c4819441b58d96719fd1caab5b9166ffe5ee304ce7688f88550c",
        [
            (
                '    return LexicalPath::join(Core::StandardPaths::user_data_directory(), "Ladybird"sv, "CrashReports"sv).string();',
                "    if (auto directory = Firefly::CrashReporting::directory_override(); directory.has_value())\n        return *directory;\n",
            )
        ],
    ),
    "CrashReport.cpp": (
        "6e6bb297690765213f6c57d9259d98655363a902e68746ffa6f955839878bbc3",
        [
            (
                "    append_system_description(builder);\n    return builder.to_byte_string();",
                "    Firefly::CrashReporting::append_description(builder, process_type);\n",
            ),
            (
                "    m_saved_name = TRY(CrashReportStore { path }.store_report(m_process_type, builder.string_view(), crashed_time));",
                "    Firefly::CrashReporting::append_saved_description(builder, m_process_type);\n",
            ),
        ],
    ),
}

APPLICATION_SOURCE = "Libraries/LibWebView/Application.cpp"
# The newer Application adds the filesystem store to profile lifecycle and browsing-data accounting.
APPLICATION_DIGESTS = (
    "3442b3eb64aaa71549200a4b0a682f3e467fe9c91929a5f93cf04a64f8b59902",
    "d15b469ec1e9ddc9751ee5e6b94359501dedeabf6d645aee55be9a388129c1a6",
    "540ae47ab61ee62dbc893ab630c4113001cb5cdcb3a9960e586a8f577731a4a6",
)
SESSION_FACTORY = """    if (auto session = the().m_private_session.strong_ref())
        return *session;
"""
OWNED_SESSION_FACTORY = """    auto* partition = Firefly::Partitions::take_factory_slot();
    if (partition && *partition)
        return **partition;
    if (!partition) {
        if (auto session = the().m_private_session.strong_ref())
            return *session;
    }
"""
SESSION_PUBLICATION = "    the().m_private_session = session;"
OWNED_SESSION_PUBLICATION = """    if (partition)
        *partition = session;
    else
        the().m_private_session = session;"""

SESSION_LOOKUP = (
    "    auto client = TRY(create_web_content_client(session_for_new_view(is_private), "
    "page_id, root_navigable_id, initial_document_state_id, move(remote_navigables), "
    "move(initial_history_entry), system_visibility_state));"
)
OWNED_SESSION_LOOKUP = """    RefPtr<BrowsingSession> session;
    ViewImplementation::for_each_view([&](ViewImplementation& view) {
        if (!view.has_traversable())
            return IterationDecision::Continue;
        auto navigable = view.traversable().find(root_navigable_id);
        if (!navigable.has_value())
            return IterationDecision::Continue;

        auto& owner = view.session();
        if (auto source = navigable->reporting_page(); source && &source->client().session() != &owner)
            return IterationDecision::Break;
        session = &owner;
        return IterationDecision::Break;
    });
    if (!session || session->is_private() != is_private)
        return Error::from_string_literal("No matching browsing session owns the navigation");

    auto client = TRY(create_web_content_client(*session, page_id, root_navigable_id, initial_document_state_id, move(remote_navigables), move(initial_history_entry), system_visibility_state));"""


def application_changes(source):
    """Keep embedded application policies and navigation bound to their native owners."""
    start = "    // Reports belong to the profile they came from, whose own setting decides what happens to them.\n"
    end = "    // Test results must not depend on the languages of the machine running the tests.\n"
    if source.count(start) != 1 or source.count(end) != 1:
        raise ValueError("Review browser crash profile ownership seam")
    block = source[source.index(start) : source.index(end)]
    # This is process metadata, not profile adoption or automatic reporting.
    # Preserve it for embedded applications too, before any report is described.
    sandbox = "    CrashReport::set_sandbox_is_disabled(m_browser_options.disable_sandbox);\n"
    if block.count(sandbox) != 1:
        raise ValueError("Review crash sandbox metadata initialization")
    discard = (
        "    if (m_settings->crash_report_sending() == CrashReportSending::NeverSend)\n"
        "        CrashReportOutbox::the().discard_all();\n"
    )
    coordination = "    bool coordinate_browser_process = !headless_mode.has_value() && !webdriver_browser_endpoint.has_value() && !m_stats_log && should_coordinate_browser_process();"
    return [
        (
            '    m_instance_data_directory = LexicalPath::join(profile_roots.data, "Ladybird"sv).string();',
            '    m_instance_data_directory = LexicalPath::join(profile_roots.data, "Ladybird"sv).string();\n'
            "    Firefly::LocalFiles::set_instance_directory(m_instance_data_directory);",
        ),
        (SESSION_FACTORY, OWNED_SESSION_FACTORY),
        (SESSION_PUBLICATION, OWNED_SESSION_PUBLICATION),
        (SESSION_LOOKUP, OWNED_SESSION_LOOKUP),
        (
            coordination,
            coordination.replace(
                "= ", "= !Firefly::CrashReporting::owns_embedded_profile() && ", 1
            ),
        ),
        (
            block,
            sandbox
            + "    if (!Firefly::CrashReporting::owns_embedded_profile()) {\n"
            + textwrap.indent(block.replace(sandbox, "").rstrip(), "    ")
            + "\n    }\n\n",
        ),
        (
            discard,
            "    if (!Firefly::CrashReporting::owns_embedded_profile()) {\n"
            + textwrap.indent(discard.rstrip(), "    ")
            + "\n    }\n",
        ),
    ]


def adapt_application(source):
    changes = application_changes(source)
    result = source
    for original, replacement in changes:
        if result.count(original) != 1:
            raise ValueError("Review missing/duplicate application ownership seam")
        result = result.replace(original, replacement)
    restored = result
    for original, replacement in reversed(changes):
        restored = restored.replace(replacement, original)
    if restored != source:
        raise ValueError("Application composition altered unrelated upstream bytes")
    return FILE_SCOPE_PREFIX + SESSION_PREFIX + PREFIX + result


def adapt(source, seams):
    if any(source.count(seam) != 1 for seam, _ in seams):
        raise ValueError("Review native crash-report source seam")
    result = PREFIX + source
    for seam, hook in seams:
        # Description metadata belongs after build/system data; the other hooks precede their seam.
        if seam.startswith("    append_system_description"):
            result = result.replace(seam, seam.replace("    return", hook + "    return"))
        else:
            result = result.replace(seam, hook + seam)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for name, (digest, seams) in FILES.items():
        source = ROOT / "vendor/ladybird/Libraries/LibWebView" / name
        original = source.read_text()
        if hashlib.sha256(source.read_bytes()).hexdigest() != digest:
            raise SystemExit("Review native crash adapters against the updated Ladybird pin")
        result = adapt(original, seams)
        restored = result.removeprefix(PREFIX)
        for _, hook in seams:
            restored = restored.replace(hook, "")
        assert restored == original
        for seam, _ in seams:
            for invalid in (original + seam, original.replace(seam, "")):
                try:
                    adapt(invalid, seams)
                except ValueError:
                    pass
                else:
                    raise AssertionError("Missing/duplicate crash seam accepted")
        output = args.output / name
        if not output.exists() or output.read_text() != result:
            output.write_text(result)
    source = ROOT / "vendor/ladybird" / APPLICATION_SOURCE
    original = source.read_text()
    if hashlib.sha256(source.read_bytes()).hexdigest() not in APPLICATION_DIGESTS:
        raise SystemExit("Review browser crash profile ownership after Ladybird update")
    result = adapt_application(original)
    for seam, _ in application_changes(original):
        for invalid in (original + seam, original.replace(seam, "")):
            try:
                adapt_application(invalid)
            except ValueError:
                pass
            else:
                raise AssertionError("Missing/duplicate application ownership seam accepted")
    output = args.output / "Application.cpp"
    if not output.exists() or output.read_text() != result:
        output.write_text(result)
    print("PASS application ownership and crash seams, exact restoration and drift refusal")


if __name__ == "__main__":
    main()
