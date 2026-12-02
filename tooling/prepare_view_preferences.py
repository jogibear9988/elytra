#!/usr/bin/env python3
"""Compose canvas, zoom, scheduling, and native tab session ownership without modifying Ladybird."""

import argparse
import hashlib
from pathlib import Path

if __package__:
    from . import prepare_canvas_ui as canvas
else:
    import prepare_canvas_ui as canvas

ROOT = Path(__file__).resolve().parents[1]
SOURCE = canvas.SOURCE
DIGEST = canvas.DIGEST
PREFIX = (
    '#include "native/zoom/View.h"\n'
    '#include "native/session/Selection.h"\n'
    '#include "native/protocol/files/ReadScope.h"\n'
    '#include "native/scheduling/View.h"\n'
)
NEEDLE = "void ViewImplementation::apply_zoom_for_current_host()\n{\n"
REPLACEMENT = NEEDLE + "    if (Firefly::Zoom::owns_view(*this))\n        return;\n"
TAB_PROCESS = (
    "        auto page = MUST(Application::the().open_page_for_new_tab(m_is_private));\n"
    "        traversable = page->traversable();\n"
    "    }"
)
TAB_SESSION = "    VERIFY(page().client().is_private() == m_is_private);"
NAVIGATE = "    traversable().begin_navigation(move(navigation));"
BROWSER_NAVIGATE = (
    "    Firefly::LocalFiles::begin_browser_navigation(traversable(), move(navigation));"
)
VIEW_SEAMS = (
    (
        "    traversable.set_view({}, *this);\n"
        "    traversable.set_system_visibility_state(system_visibility_state);",
        "    traversable.set_view({}, *this);\n"
        "    auto visibility = Firefly::ViewScheduling::update_visibility(*this, system_visibility_state);\n"
        "    traversable.set_system_visibility_state(visibility.effective);",
    ),
    (
        "ViewImplementation::~ViewImplementation()\n{\n",
        "ViewImplementation::~ViewImplementation()\n{\n"
        "    Firefly::ViewScheduling::forget(*this);\n",
    ),
    (
        """void ViewImplementation::set_system_visibility_state(Web::HTML::VisibilityState visibility_state)
{
    if (traversable().system_visibility_state() == visibility_state)
        return;
""",
        """void ViewImplementation::set_system_visibility_state(Web::HTML::VisibilityState visibility_state)
{
    auto update = Firefly::ViewScheduling::update_visibility(*this, visibility_state);
    visibility_state = update.effective;
    if (traversable().system_visibility_state() == visibility_state) {
        if (update.physical_changed)
            report_permission_presence();
        return;
    }
""",
    ),
    (
        "    auto visible = traversable().system_visibility_state() == Web::HTML::VisibilityState::Visible;\n"
        "    session().permission_manager->set_view_presence(view_id(), permission_origin(), visible);",
        """    auto physical = Firefly::ViewScheduling::physical_visibility(*this, traversable().system_visibility_state());
    session().permission_manager->set_view_presence(view_id(), permission_origin(), physical == Web::HTML::VisibilityState::Visible);""",
    ),
    (
        NAVIGATE + "\n    if (traversable().has_uncommitted_navigation())",
        BROWSER_NAVIGATE + "\n    if (traversable().has_uncommitted_navigation())",
    ),
    (
        "    prepare_for_navigation_after_crash(NavigationToRetry { url, prepare_navigation_to_retry(navigation) });\n"
        + NAVIGATE,
        "    prepare_for_navigation_after_crash(NavigationToRetry { url, prepare_navigation_to_retry(navigation) });\n"
        + BROWSER_NAVIGATE,
    ),
    (
        "    , m_session(Application::session_for_new_view(is_private))",
        "    , m_session(Firefly::Partitions::session_for_view(is_private))",
    ),
    (
        TAB_PROCESS,
        """        auto& application = Application::the();
        auto page = [&]() -> ErrorOr<NonnullRefPtr<WebContentPage>> {
            if (m_session.ptr() == &Application::default_session())
                return application.open_page_for_new_tab(IsPrivate::No);
            auto client = TRY(application.launch_web_content_process_without_page(*m_session));
            return client->open_initial_page_for_new_top_level_traversable();
        }();
        traversable = MUST(page)->traversable();
    } else {
        auto page = traversable->display_page();
        VERIFY(page && page->client().is_private() == m_is_private);
        if (m_owner_view_id.has_value()) {
            auto owner = find_view_by_id(*m_owner_view_id);
            VERIFY(owner.has_value() && &owner->session() == &page->client().session());
        }
        m_session = page->client().session();
    }""",
    ),
    (TAB_SESSION, "    VERIFY(&page().client().session() == m_session.ptr());"),
)


def revert(output):
    """Undo only the owned seams, refusing missing or repeated compositions."""
    if not output.startswith(PREFIX + canvas.PREFIX):
        raise ValueError("Review view preferences adapter prefix")
    if output.count(PREFIX) != 1 or output.count(canvas.PREFIX) != 1:
        raise ValueError("Review repeated view preferences adapter prefix")
    if output.count(REPLACEMENT) != 1 or output.count(canvas.REPLACEMENT) != 1:
        raise ValueError("Review view preferences adapter reversal")
    for seam, replacement in VIEW_SEAMS:
        if output.count(replacement) != 1:
            raise ValueError("Review native view preference reversal")
        output = output.replace(replacement, seam)
    return (
        output.removeprefix(PREFIX + canvas.PREFIX)
        .replace(REPLACEMENT, NEEDLE)
        .replace(canvas.REPLACEMENT, canvas.NEEDLE)
    )


def adapt(original):
    """Preserve the existing canvas composition and unowned upstream zoom policy."""
    if original.count(NEEDLE) != 1 or PREFIX in original or REPLACEMENT in original:
        raise ValueError("Review owned-view zoom seam after upstream change")
    output = PREFIX + canvas.adapt(original).replace(NEEDLE, REPLACEMENT)
    for seam, replacement in VIEW_SEAMS:
        if output.count(seam) != 1 or replacement in output:
            raise ValueError("Review native view preference seam after upstream change")
        output = output.replace(seam, replacement)
    if revert(output) != original:
        raise ValueError("View preferences adapter changed unrelated source bytes")
    return output


def prepare(source, output_dir):
    """Validate source and reversal before creating or replacing any output."""
    data = Path(source).read_bytes()
    if hashlib.sha256(data).hexdigest() != DIGEST:
        raise ValueError(f"Review view preferences source pin after Ladybird update: {SOURCE}")
    original = data.decode("utf-8")
    output = adapt(original)
    for invalid in (
        original.replace(NEEDLE, ""),
        original + NEEDLE,
        PREFIX + original,
        original.replace(canvas.NEEDLE, ""),
        original + canvas.NEEDLE,
        canvas.PREFIX + original,
        *(
            invalid
            for seam, _ in VIEW_SEAMS
            for invalid in (original.replace(seam, ""), original + seam)
        ),
        output,
    ):
        try:
            adapt(invalid)
        except ValueError:
            pass
        else:
            raise AssertionError("View preferences accepted missing/duplicate/repeated seam")
    target = Path(output_dir) / "ViewImplementation.cpp"
    if not target.exists() or target.read_bytes() != output.encode():
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(output.encode())
    return target


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    try:
        prepare(ROOT / "vendor/ladybird" / SOURCE, args.output_dir)
    except ValueError as error:
        raise SystemExit(str(error)) from error
    print("PASS view preferences and session pin, exact reversal and seam drift refusal")


if __name__ == "__main__":
    main()
