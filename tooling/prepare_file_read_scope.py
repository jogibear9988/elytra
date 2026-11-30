#!/usr/bin/env python3
"""Compose browser file provenance and scoped page and worker opens."""

import argparse
import hashlib
from pathlib import Path
from prepare_permission_hooks import PINS as PERMISSION_PINS

ROOT = Path(__file__).resolve().parents[1]
PREFIX = '#include "native/protocol/files/ReadScope.h"\n'
PINS = {
    "NavigationLoader.cpp": ("fca7ac0adc85fdaeaa8a82d0212afc16fa8f404b392844531e5ba1c1add16806",),
    "WorkerAgentManager.cpp": ("58eb107e737b02f9b9b90d5f51e3b6c61ceb1aa97b0844217dcb561969642ec9",),
    "WebWorkerClient.cpp": (
        "7ee65f9e64ecc9aa1dba13b5fa8179af4018e9d02dbbb35320a6c816b22b02cf",
        "44615b851b3a50501b50fcbfb18f39a928c76addd9cb8d2c2c3160d2d4c99d95",
    ),
    "WebContentPage.cpp": PERMISSION_PINS["WebContentPage.cpp"][1],
}

OPEN = """    auto file = open_local_file_for_renderer(path);
    if (file.is_error())
        async_handle_file_return(file.error().code(), {}, request_id);
    else
        async_handle_file_return(0, file.release_value(), request_id);
}

// NB: For a file input, Element Send Keys selects the files listed in its text."""
PAGE = (
    (
        '    if (navigation.url.scheme() == "file"sv && !may_navigate_to_a_local_file(requesting_client))',
        '    if (navigation.url.scheme() == "file"sv && (!navigation.source_snapshot_params.fetch_client.has_value() || !may_navigate_to_a_local_file(requesting_client)))',
    ),
    (
        '    if (start_request.has_value() && url.scheme() == "file"sv && !may_navigate_to_a_local_file(client())) {',
        '    if (start_request.has_value() && url.scheme() == "file"sv && (!start_request->source_snapshot_params.fetch_client.has_value() || !may_navigate_to_a_local_file(client()))) {',
    ),
    (
        "    ongoing_navigation->state = CanonicalNavigation::CreatingNavigationParams { NavigationLoader::create(move(population_request), NavigationLoader::MayReadLocalFile::Yes) };",
        """    auto loader = NavigationLoader::create(move(population_request), NavigationLoader::MayReadLocalFile::Yes);
    if (loader->request().history_entry.url.scheme() == "file"sv) {
        Firefly::LocalFiles::constrain_navigation(*loader, client(), loader->request().source_snapshot_params);
        Firefly::LocalFiles::bind_intercepted_navigation(*loader, *navigable);
    }
    ongoing_navigation->state = CanonicalNavigation::CreatingNavigationParams { move(loader) };""",
    ),
    (
        OPEN,
        OPEN.replace(
            "open_local_file_for_renderer(path)",
            "Firefly::LocalFiles::open_for_page(*this, path)",
            1,
        ),
    ),
)

LOADER = (
    (
        """    Threading::ThreadPool::the().submit([weak_this = make_weak_ptr(), path = m_requested_url.file_path(), event_loop = Core::EventLoop::current_weak()] mutable {""",
        """    auto firefly_open = Firefly::LocalFiles::navigation_opener(*this);
    Threading::ThreadPool::the().submit([weak_this = make_weak_ptr(), path = m_requested_url.file_path(), event_loop = Core::EventLoop::current_weak(), firefly_open = move(firefly_open)] mutable {""",
    ),
    (
        "TRY(open_local_file_for_renderer(path)).take_fd()",
        "TRY(firefly_open(path)).take_fd()",
    ),
    (
        "        auto read_local_file = [&] -> ErrorOr<LocalFile> {\n",
        "        Optional<ByteString> firefly_opened_path;\n"
        "        auto read_local_file = [&] -> ErrorOr<LocalFile> {\n",
    ),
    (
        """            auto stat = TRY(file->stat());
            return LocalFile { TRY(file->read_until_eof()), stat.st_mtime };""",
        """            auto stat = TRY(file->stat());
            if (auto opened_path = Firefly::LocalFiles::descriptor_path(file->fd()); !opened_path.is_error())
                firefly_opened_path = opened_path.release_value();
            return LocalFile { TRY(file->read_until_eof()), stat.st_mtime };""",
    ),
    (
        """        event_loop->deferred_invoke([weak_this = move(weak_this), local_file = move(local_file)] mutable {
            if (auto* loader = weak_this.ptr())
                loader->did_read_local_file_for_response(move(local_file));
        });""",
        """        event_loop->deferred_invoke([weak_this = move(weak_this), local_file = move(local_file), firefly_opened_path = move(firefly_opened_path)] mutable {
            if (auto* loader = weak_this.ptr()) {
                if (loader->m_completion_steps && !local_file.is_error() && firefly_opened_path.has_value())
                    Firefly::LocalFiles::record_read(*loader, firefly_opened_path.release_value());
                loader->did_read_local_file_for_response(move(local_file));
            }
        });""",
    ),
    (
        """    m_result->document_id = document.id();
    // NB: The process that created the navigation params has no say in the PDF viewer's origin.""",
        """    m_result->document_id = document.id();
    if (m_requested_url.equals(document.creation_url(), URL::ExcludeFragment::Yes))
        Firefly::LocalFiles::bind_document(*this, document);
    // NB: The process that created the navigation params has no say in the PDF viewer's origin.""",
    ),
)


WORKER_OPEN = """    auto file = open_local_file_for_renderer(path);
    if (file.is_error())
        async_handle_file_return(file.error().code(), {}, request_id);
    else
        async_handle_file_return(0, file.release_value(), request_id);
}"""

CHANGES = {
    "NavigationLoader.cpp": LOADER,
    "WebContentPage.cpp": PAGE,
    "WebWorkerClient.cpp": (
        (
            WORKER_OPEN,
            WORKER_OPEN.replace(
                "open_local_file_for_renderer(path)",
                "Firefly::LocalFiles::open_for_worker(*this, path)",
                1,
            ),
        ),
    ),
    "WorkerAgentManager.cpp": (
        (
            "    client.set_inside_settings(move(inside_settings), may_read_local_files);",
            "    client.set_inside_settings(move(inside_settings), may_read_local_files);\n"
            "    Firefly::LocalFiles::bind_worker(client, outside_settings);",
        ),
        (
            """            if (!agent.closing) {
                // FIXME: 11.3.""",
            """            if (!agent.closing) {
                if (!Firefly::LocalFiles::can_share_worker(*agent.client, *outside_settings))
                    return {};

                // FIXME: 11.3.""",
        ),
    ),
}


def compose(name, source):
    if name not in PINS:
        raise ValueError(f"Unknown file read scope input: {name}")
    changes = CHANGES[name]
    if PREFIX in source:
        raise ValueError(f"File read scope already composed: {name}")
    output = source
    for old, new in changes:
        if output.count(old) != 1 or new in output:
            raise ValueError(f"Review file read scope seam: {name}")
        output = output.replace(old, new, 1)

    restored = output
    for old, new in reversed(changes):
        if restored.count(new) != 1:
            raise ValueError(f"Review file read scope reversal: {name}")
        restored = restored.replace(new, old, 1)
    if restored != source:
        raise ValueError(f"File scope composition changed unrelated bytes: {name}")
    return PREFIX + output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--upstream", type=Path, default=ROOT / "vendor/ladybird")
    parser.add_argument("--only", choices=PINS)
    args = parser.parse_args()
    for name in (args.only,) if args.only else PINS:
        relative = Path("Libraries/LibWebView") / name
        raw = (ROOT / "vendor/ladybird" / relative).read_bytes()
        if hashlib.sha256(raw).hexdigest() not in PINS[name]:
            raise SystemExit(f"Review pinned file read scope source: {name}")
        original = (args.upstream / relative).read_text()
        output = compose(name, original)
        changes = CHANGES[name]
        for invalid in (
            output,
            *(original + old for old, _ in changes),
            *(original.replace(old, "") for old, _ in changes),
        ):
            try:
                compose(name, invalid)
            except ValueError:
                pass
            else:
                raise AssertionError(f"Invalid file scope source accepted: {name}")
        args.output_dir.mkdir(parents=True, exist_ok=True)
        target = args.output_dir / name
        if not target.exists() or target.read_text() != output:
            target.write_text(output)
    print("PASS browser file read scope seams, exact source reversal and drift refusal")


if __name__ == "__main__":
    main()
