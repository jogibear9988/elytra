#!/usr/bin/env python3
"""Add one authenticated synchronous permission query; preserve every upstream IPC ID."""

import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
from generate_byte_bootstrap import GENERATOR, GENERATOR_SHA, message_ids, option, replace_option

ENDPOINT = ("Services", "WebContent", "WebContentClient.ipc")
# 2ac1a9e62 adds a native filesystem request before Elytra's appended IPC.
# Preserve the generated IDs for both reviewed upstream endpoints.
INPUT_SHAS = {
    "d87c90ed77b8823e2a38e251ea21fb85878fde3c6adb8c2f56cfd12508031915",
    "2e3aef45a27efebc042dfa63d629386e50a67504a2e9dc5f51349a6a5cc60991",
}
METHOD = "\n    [NotRouted] firefly_permission_check(u64 page, u64 document_ns, u64 document_local, u64 epoch, String name) => (bool granted)\n"
INCLUDE = "#include <LibIPC/FireflyBootstrap.h>\n"
DECLARATION = "    virtual Messages::WebContentClient::FireflyPermissionCheckResponse firefly_permission_check(u64 page, u64 document_ns, u64 document_local, u64 epoch, String name) = 0;"
BODY = """    virtual Messages::WebContentClient::FireflyPermissionCheckResponse firefly_permission_check(u64 page, u64 document_ns, u64 document_local, u64 epoch, String name)
    {
        return Firefly::Bytes::accept_permission_check(*this, page, document_ns, document_local, epoch, name);
    }"""


FILE_METHOD = "\n    [NotRouted] firefly_file_access_request(u64 page, u64 document_ns, u64 document_local, u64 request, JsonValue metadata, ByteBuffer bytes) =|\n"
FILE_DECLARATION = "    virtual void firefly_file_access_request(u64 page, u64 document_ns, u64 document_local, u64 request, JsonValue metadata, ByteBuffer bytes) = 0;"
FILE_BODY = """    virtual void firefly_file_access_request(u64 page, u64 document_ns, u64 document_local, u64 request, JsonValue metadata, ByteBuffer bytes)
    {
        Firefly::Bytes::accept_file_access_request(*this, page, document_ns, document_local, request, move(metadata), move(bytes));
    }"""


def extend(source):
    if (
        source.count("endpoint WebContentClient routed by Web::PageId page_id") != 1
        or not source.endswith("}\n")
        or "firefly_file_access_request" in source
        or "firefly_permission_check" in source
    ):
        raise ValueError("Review private permission endpoint seam")
    return INCLUDE + source[:-2] + METHOD + FILE_METHOD + "}\n"


def main():
    arguments = sys.argv[1:]
    input_path = Path(option(arguments, "--input")).resolve()
    if (
        input_path.parts[-3:] != ENDPOINT
        or option(arguments, "--header-name") != "WebContentClientEndpoint.h"
    ):
        raise ValueError("Permission generator selected for wrong endpoint")
    if hashlib.sha256(input_path.read_bytes()).hexdigest() not in INPUT_SHAS:
        raise ValueError(f"Review permission IPC after upstream update: {input_path}")
    if hashlib.sha256(GENERATOR.read_bytes()).hexdigest() != GENERATOR_SHA:
        raise ValueError(f"Review permission IPC generator after upstream update: {GENERATOR}")
    output = Path(option(arguments, "--output"))
    implementation = Path(option(arguments, "--implementation"))
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix="firefly-permission-query-", dir=output.parent
    ) as temporary:
        directory = Path(temporary)
        old_header, old_cpp = directory / "original.h", directory / "original.cpp"
        baseline = replace_option(
            replace_option(arguments, "--output", old_header), "--implementation", old_cpp
        )
        subprocess.run([sys.executable, str(GENERATOR), *baseline], check=True)
        source = input_path.read_text()
        adapted = extend(source)
        assert adapted.removeprefix(INCLUDE).replace(METHOD, "").replace(FILE_METHOD, "") == source
        definition = directory / "WebContentClient.ipc"
        definition.write_text(adapted)
        subprocess.run(
            [sys.executable, str(GENERATOR), *replace_option(arguments, "--input", definition)],
            check=True,
        )
        header = output.read_text()
        before, after = message_ids(old_header.read_text()), message_ids(header)
        if (
            len(after) != len(before) + 3
            or any(after.get(name) != value for name, value in before.items())
            or after.get("FireflyPermissionCheck") != max(before.values()) + 1
            or after.get("FireflyPermissionCheckResponse") != max(before.values()) + 2
            or after.get("FireflyFileAccessRequest") != max(before.values()) + 3
        ):
            raise ValueError("Permission query changed existing native IPC IDs")
        if (
            header.count(DECLARATION) != 1
            or header.count(FILE_DECLARATION) != 1
            or not implementation.is_file()
        ):
            raise ValueError("Review permission query generated stub seam")
        output.write_text(header.replace(DECLARATION, BODY).replace(FILE_DECLARATION, FILE_BODY))
        for invalid in (source + METHOD, "", adapted):
            try:
                extend(invalid)
            except ValueError:
                pass
            else:
                raise AssertionError("Duplicate/ambiguous permission query accepted")
    print(f"PASS native permission query; preserved {len(before)} existing message IDs")


if __name__ == "__main__":
    main()
