#!/usr/bin/env python3
"""Compose provenance from a real browser file read into the pinned page open path."""

import argparse
import hashlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PREFIX = '#include "native/protocol/files/ReadScope.h"\n'
PINS = {
    "NavigationLoader.cpp": "fca7ac0adc85fdaeaa8a82d0212afc16fa8f404b392844531e5ba1c1add16806",
    "WebContentPage.cpp": "730ac5af07231c7882a02611ffc914e3d3953fb67eb878ae9f8a3a108e0eea1f",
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


def compose(name, source):
    if name not in PINS:
        raise ValueError(f"Unknown file read scope input: {name}")
    changes = LOADER if name == "NavigationLoader.cpp" else PAGE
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
    args = parser.parse_args()
    for name, expected in PINS.items():
        raw = (ROOT / "vendor/ladybird/Libraries/LibWebView" / name).read_bytes()
        if hashlib.sha256(raw).hexdigest() != expected:
            raise SystemExit(f"Review pinned file read scope source: {name}")
        original = raw.decode()
        output = compose(name, original)
        changes = LOADER if name == "NavigationLoader.cpp" else PAGE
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
