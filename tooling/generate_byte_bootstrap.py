#!/usr/bin/env python3
"""Append trusted endpoint handoffs using the unchanged pinned IPC generator."""

import hashlib
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
ENDPOINT = ("Services", "WebContent", "WebContentServer.ipc")
GENERATOR = ROOT / "vendor/ladybird/Meta/Generators/generate_ipc_definitions.py"
# Reviewed 55a562cf: the new media, credential and text services retain
# the C++ endpoint routing and preserve the private NotRouted handoffs.
INPUT_SHA = "25a8d2bea03affa60a7401e48c3226940d108f39489bcbeeb8b44ead845ce129"
GENERATOR_SHA = "5323d871c42d0e157ac33a3a42ef1ecbebbfe81ad5971213fa76aaf374265564"
INCLUDE = "#include <LibIPC/FireflyBootstrap.h>\n"
METHOD = "\n    [NotRouted] firefly_connect_byte_channel(IPC::TransportHandle handle, u64 high, u64 low) =|\n"
DECLARATION = "    virtual void firefly_connect_byte_channel(IPC::TransportHandle handle, u64 high, u64 low) = 0;"
BODY = """    virtual void firefly_connect_byte_channel(IPC::TransportHandle handle, u64 high, u64 low)
    {
        Firefly::Bytes::accept_bootstrap(move(handle), high, low);
    }"""

NAV_METHOD = "\n    [NotRouted] firefly_connect_navigation(IPC::TransportHandle handle, u64 page, u64 ns, u64 local, Utf16String navigation, String url, u64 epoch) =|\n"
NAV_DECLARATION = "    virtual void firefly_connect_navigation(IPC::TransportHandle handle, u64 page, u64 ns, u64 local, Utf16String navigation, String url, u64 epoch) = 0;"
NAV_BODY = """    virtual void firefly_connect_navigation(IPC::TransportHandle handle, u64 page, u64 ns, u64 local, Utf16String navigation, String url, u64 epoch)
    {
        Firefly::Bytes::accept_navigation(*this, move(handle), page, ns, local, move(navigation), move(url), epoch);
    }"""

DOC_METHOD = "\n    [NotRouted] firefly_connect_document(IPC::TransportHandle handle, u64 page, u64 ns, u64 local, u64 document_ns, u64 document_local, Utf16String navigation, String url, u64 epoch) =|\n"
DOC_DECLARATION = "    virtual void firefly_connect_document(IPC::TransportHandle handle, u64 page, u64 ns, u64 local, u64 document_ns, u64 document_local, Utf16String navigation, String url, u64 epoch) = 0;"
DOC_BODY = """    virtual void firefly_connect_document(IPC::TransportHandle handle, u64 page, u64 ns, u64 local, u64 document_ns, u64 document_local, Utf16String navigation, String url, u64 epoch)
    {
        Firefly::Bytes::accept_document(*this, move(handle), page, ns, local, document_ns, document_local, move(navigation), move(url), epoch);
    }"""

IPC_METHOD = "\n    [NotRouted] firefly_connect_ipc(IPC::TransportHandle handle, u64 page, u64 ns, u64 local, u64 document_ns, u64 document_local, String realm, u64 epoch) =|\n"
IPC_DECLARATION = "    virtual void firefly_connect_ipc(IPC::TransportHandle handle, u64 page, u64 ns, u64 local, u64 document_ns, u64 document_local, String realm, u64 epoch) = 0;"
IPC_BODY = """    virtual void firefly_connect_ipc(IPC::TransportHandle handle, u64 page, u64 ns, u64 local, u64 document_ns, u64 document_local, String realm, u64 epoch)
    {
        Firefly::Bytes::accept_ipc(*this, move(handle), page, ns, local, document_ns, document_local, move(realm), epoch);
    }"""

POLICY_METHOD = "\n    [NotRouted] firefly_file_protocol_policy(u64 generation, bool active) =|\n"
POLICY_DECLARATION = (
    "    virtual void firefly_file_protocol_policy(u64 generation, bool active) = 0;"
)
POLICY_BODY = """    virtual void firefly_file_protocol_policy(u64 generation, bool active)
    {
        Firefly::Bytes::accept_file_policy(*this, generation, active);
    }"""


PERMISSION_METHOD = (
    "\n    [NotRouted] firefly_permission_policy(u64 epoch, bool check, bool request) =|\n"
)
PERMISSION_DECLARATION = (
    "    virtual void firefly_permission_policy(u64 epoch, bool check, bool request) = 0;"
)
PERMISSION_BODY = """    virtual void firefly_permission_policy(u64 epoch, bool check, bool request)
    {
        Firefly::Bytes::accept_permission_policy(*this, epoch, check, request);
    }"""


FILE_METHOD = "\n    [NotRouted] firefly_file_access_reply(u64 page, u64 document_ns, u64 document_local, u64 request, JsonValue metadata, ByteBuffer bytes, Optional<IPC::File> file) =|\n"
FILE_DECLARATION = "    virtual void firefly_file_access_reply(u64 page, u64 document_ns, u64 document_local, u64 request, JsonValue metadata, ByteBuffer bytes, Optional<IPC::File> file) = 0;"
FILE_BODY = """    virtual void firefly_file_access_reply(u64 page, u64 document_ns, u64 document_local, u64 request, JsonValue metadata, ByteBuffer bytes, Optional<IPC::File> file)
    {
        Firefly::Bytes::accept_file_access_reply(*this, page, document_ns, document_local, request, move(metadata), move(bytes), move(file));
    }"""


def extend(source):
    if (
        source.count("endpoint WebContentServer routed by Web::PageId page_id") != 1
        or not source.endswith("}\n")
        or "firefly_file_access_reply" in source
        or "firefly_connect_byte_channel" in source
        or "firefly_connect_navigation" in source
        or "firefly_connect_document" in source
        or "firefly_connect_ipc" in source
        or "firefly_file_protocol_policy" in source
        or "firefly_permission_policy" in source
    ):
        raise ValueError("Review pinned control endpoint layout")
    result = (
        INCLUDE
        + source[:-2]
        + METHOD
        + NAV_METHOD
        + DOC_METHOD
        + IPC_METHOD
        + POLICY_METHOD
        + PERMISSION_METHOD
        + FILE_METHOD
        + "}\n"
    )
    assert (
        result.removeprefix(INCLUDE)
        .replace(METHOD, "")
        .replace(NAV_METHOD, "")
        .replace(DOC_METHOD, "")
        .replace(IPC_METHOD, "")
        .replace(POLICY_METHOD, "")
        .replace(PERMISSION_METHOD, "")
        .replace(FILE_METHOD, "")
        == source
    )
    return result


def message_ids(header):
    matches = re.findall(r"enum class MessageID : i32 \{\n(.*?)\n\};", header, re.S)
    if len(matches) != 1:
        raise ValueError("Review generated message ID declaration")
    return {
        name: int(number) for name, number in re.findall(r"^\s*(\w+) = (\d+),$", matches[0], re.M)
    }


def option(arguments, name):
    if arguments.count(name) != 1:
        raise ValueError(f"Expected one {name}")
    return arguments[arguments.index(name) + 1]


def replace_option(arguments, name, value):
    result = list(arguments)
    result[result.index(name) + 1] = str(value)
    return result


def main():
    arguments = sys.argv[1:]
    input_path = Path(option(arguments, "--input")).resolve()
    if (
        input_path.parts[-3:] != ENDPOINT
        or option(arguments, "--header-name") != "WebContentServerEndpoint.h"
    ):
        raise ValueError("Owned bootstrap generator selected for wrong endpoint")
    for path, expected in ((input_path, INPUT_SHA), (GENERATOR, GENERATOR_SHA)):
        if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise ValueError("Review byte control generator against the updated Ladybird pin")
    output = Path(option(arguments, "--output"))
    implementation = Path(option(arguments, "--implementation"))
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix="firefly-byte-control-", dir=output.parent
    ) as directory:
        directory = Path(directory)
        original_header, original_cpp = directory / "original.h", directory / "original.cpp"
        baseline = replace_option(
            replace_option(arguments, "--output", original_header), "--implementation", original_cpp
        )
        subprocess.run([sys.executable, str(GENERATOR), *baseline], check=True)
        definition = directory / "WebContentServer.ipc"
        definition.write_text(extend(input_path.read_text()))
        subprocess.run(
            [sys.executable, str(GENERATOR), *replace_option(arguments, "--input", definition)],
            check=True,
        )
        header = output.read_text()
        before, after = message_ids(original_header.read_text()), message_ids(header)
        if (
            not before
            or len(after) != len(before) + 7
            or any(after.get(name) != number for name, number in before.items())
            or after.get("FireflyConnectByteChannel") != max(before.values()) + 1
            or after.get("FireflyConnectNavigation") != max(before.values()) + 2
            or after.get("FireflyConnectDocument") != max(before.values()) + 3
            or after.get("FireflyConnectIpc") != max(before.values()) + 4
            or after.get("FireflyFileProtocolPolicy") != max(before.values()) + 5
            or after.get("FireflyPermissionPolicy") != max(before.values()) + 6
            or after.get("FireflyFileAccessReply") != max(before.values()) + 7
        ):
            raise ValueError("Existing control message IDs changed")
        if (
            header.count(DECLARATION) != 1
            or header.count(NAV_DECLARATION) != 1
            or header.count(DOC_DECLARATION) != 1
            or header.count(IPC_DECLARATION) != 1
            or header.count(POLICY_DECLARATION) != 1
            or header.count(PERMISSION_DECLARATION) != 1
            or header.count(FILE_DECLARATION) != 1
            or not implementation.is_file()
        ):
            raise ValueError("Review owned control stub seam")
        header = (
            header.replace(DECLARATION, BODY)
            .replace(NAV_DECLARATION, NAV_BODY)
            .replace(DOC_DECLARATION, DOC_BODY)
            .replace(IPC_DECLARATION, IPC_BODY)
            .replace(POLICY_DECLARATION, POLICY_BODY)
            .replace(PERMISSION_DECLARATION, PERMISSION_BODY)
            .replace(FILE_DECLARATION, FILE_BODY)
        )
        output.write_text(header)
        # A duplicate declaration must fail rather than gain another control route.
        try:
            extend(definition.read_text())
        except ValueError:
            pass
        else:
            raise AssertionError("Duplicate native control method accepted")
    print(f"PASS native byte control generation; preserved {len(before)} upstream message IDs")


if __name__ == "__main__":
    main()
