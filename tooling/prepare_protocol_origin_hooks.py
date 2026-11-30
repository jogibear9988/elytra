#!/usr/bin/env python3
"""Compose origin, fetch-scheme and helper-launch seams without editing pinned Ladybird sources."""

import argparse
import hashlib
from pathlib import Path
from prepare_file_read_scope import compose as scope_compose

ROOT = Path(__file__).resolve().parents[1]
HELPER_PREFIX = '#include "native/permissions/Hooks.h"\n#include "native/web-request/Policy.h"\n'
NAVIGATION_PREFIX = '#include "native/protocol/files/Limits.h"\n'
PREFIX = '#include "native/protocol/OriginPolicy.h"\n#include "native/protocol/FilePolicy.h"\n'
ENTRIES = {
    "FetchURL.cpp": (
        "Libraries/LibWebCommon/Fetch/Infrastructure/URL.cpp",
        "4b80c8ec28036075fb142b475d0459df3b80a0181779a00ccb74f866e4524d33",
        '    // A fetch scheme is "about", "blob", "data", "file", or an HTTP(S) scheme.\n',
        "    if (Firefly::Protocols::is_standard_scheme(scheme))\n        return true;\n\n",
    ),
    "HelperProcess.cpp": (
        "Libraries/LibWebView/HelperProcess.cpp",
        "89de3318fbb8498ed7b343d1ff790aa8bc9f3f0cbc5785edcceb4987797880ff",
        '    auto client = TRY(launch_server_process<WebView::WebContentClient>("ladybird-render"sv, move(arguments), session.is_private(), session, initial_page_id, root_navigable_id));\n',
        '    if (auto configuration = Firefly::Protocols::configuration_for_helper_launch(); configuration.has_value())\n        arguments.append(ByteString::formatted("--firefly-origin-policy={}", *configuration));\n    if (Firefly::Protocols::file_policy_snapshot().generation != 0)\n        arguments.append(ByteString::formatted("--firefly-file-policy={}", Firefly::Protocols::file_policy_for_helper_launch()));\n\n',
    ),
    "NavigationLoader.cpp": (
        "Libraries/LibWebView/NavigationLoader.cpp",
        "538e080995cd6276d53ad4f003a0883038ae2989b228a31cb279fe7d9925ea6c",
        "            // NB: Only the UI process reads the file, so a response for it that names a body is made up.\n",
        """            // The trusted Firefly host supplies an explicitly empty file grant
            // for a main-process interception. It can carry a bounded in-memory
            // response for that URL, but can never fall back to a disk read.
            auto const* roots = m_local_file_access.get_pointer<Vector<LocalFileRoot>>();
            if (roots && roots->is_empty()) {
                auto const* bytes = navigation_params->response.body.get_pointer<ByteBuffer>();
                did_acquire(Firefly::Protocols::file_policy_snapshot().active
                    && response_url.equals(m_requested_url, URL::ExcludeFragment::Yes)
                    && bytes && bytes->size() <= Firefly::Protocols::navigation_body_limit);
                return;
            }
""",
    ),
    "SecureContexts.cpp": (
        "Libraries/LibWebCommon/SecureContexts/AbstractOperations.cpp",
        "1e707372217a9a397c008ba6f3d8864a21295215a27145e90d2441692a7215e6",
        '    // 7. If origin’s scheme component is one which the user agent considers to be authenticated, return "Potentially Trustworthy".\n',
        "    if (Firefly::Protocols::is_secure_origin(origin))\n        return Trustworthiness::PotentiallyTrustworthy;\n\n",
    ),
}


def adapt(source, seam, hook, extra_prefix=""):
    if source.count(seam) != 1:
        raise ValueError("Missing or ambiguous custom origin seam")
    result = extra_prefix + PREFIX + source.replace(seam, hook + seam)
    assert result.removeprefix(extra_prefix + PREFIX).replace(hook + seam, seam) == source
    return result


def prepare(output, selected):
    planned = {}
    for name in selected:
        relative, digest, seam, hook = ENTRIES[name]
        data = (ROOT / "vendor/ladybird" / relative).read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(
                f"Review owned protocol origin seam before updating Ladybird: {relative}"
            )
        source = data.decode("utf-8")
        extra_prefix = {
            "HelperProcess.cpp": HELPER_PREFIX,
            "NavigationLoader.cpp": NAVIGATION_PREFIX,
        }.get(name, "")
        if name == "HelperProcess.cpp":
            hook += (
                "    if (Firefly::Permissions::active()) {\n"
                "        auto permission_policy = Firefly::Permissions::policy();\n"
                "        if (permission_policy.epoch > 0)\n"
                '            arguments.append(ByteString::formatted("--firefly-permission-policy={}:{}:{}", permission_policy.epoch, permission_policy.check_enabled ? 1 : 0, permission_policy.request_enabled ? 1 : 0));\n'
                "    }\n\n"
            )
            hook += (
                "    if (auto web_request_policy = Firefly::WebRequest::policy(); web_request_policy.epoch > 0)\n"
                '        arguments.append(ByteString::formatted("--firefly-web-request-policy={}:{}:{}", web_request_policy.epoch, web_request_policy.before ? 1 : 0, web_request_policy.headers ? 1 : 0));\n\n'
            )
        planned[name] = adapt(source, seam, hook, extra_prefix)
        if name == "NavigationLoader.cpp":
            planned[name] = scope_compose(name, planned[name])
        if name == "HelperProcess.cpp":
            guarded_file_argument = (
                "    if (Firefly::Protocols::file_policy_snapshot().generation != 0)\n"
                '        arguments.append(ByteString::formatted("--firefly-file-policy={}", '
                "Firefly::Protocols::file_policy_for_helper_launch()));\n"
            )
            if planned[name].count(guarded_file_argument) != 1:
                raise AssertionError("Default upstream helper must not receive private file flags")
            guarded_permission_argument = (
                "    if (Firefly::Permissions::active()) {\n"
                "        auto permission_policy = Firefly::Permissions::policy();\n"
                "        if (permission_policy.epoch > 0)\n"
            )
            if (
                planned[name].count(guarded_permission_argument) != 1
                or planned[name].count("--firefly-permission-policy=") != 1
            ):
                raise AssertionError(
                    "Unconfigured upstream helper must not receive private permission flags"
                )
            if (
                planned[name].count("--firefly-web-request-policy=") != 1
                or planned[name].count("web_request_policy.epoch > 0") != 1
            ):
                raise AssertionError(
                    "Unconfigured upstream helper must not receive webRequest flags"
                )
        elif (
            HELPER_PREFIX in planned[name]
            or "--firefly-permission-policy=" in planned[name]
            or "--firefly-web-request-policy=" in planned[name]
        ):
            raise AssertionError("Native permission launcher dependency leaked into LibWebCommon")
        for invalid in ["", source + seam, source.replace(seam, "")]:
            try:
                adapt(invalid, seam, hook, extra_prefix)
            except ValueError:
                pass
            else:
                raise AssertionError("Missing/duplicate origin seam accepted")
    if output is not None:
        output.mkdir(parents=True, exist_ok=True)
        for name, text in planned.items():
            path = output / name
            data = text.encode("utf-8")
            if not path.exists() or path.read_bytes() != data:
                path.write_bytes(data)
    print(
        "PASS protocol origin seams, drift refusal and exact byte preservation: "
        + ", ".join(selected)
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--only", action="append", choices=ENTRIES)
    args = parser.parse_args()
    prepare(args.output, args.only or list(ENTRIES))


if __name__ == "__main__":
    main()
