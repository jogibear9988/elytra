#!/usr/bin/env python3
"""Bind dedicated-worker fetch scope at pinned native admission and agent lifetime seams."""

import argparse
import hashlib
from pathlib import Path

# The worker transport and GC changes preserve the admission, publication,
# and teardown order used by these hooks.
# The newer page clients add synchronous origin-private filesystem methods.
ROOT = Path(__file__).resolve().parents[1]
PINS = {
    "WorkerPageClient.cpp": (
        "Services/WebContent/PageClient.cpp",
        (
            "1b8a68a5e857e1d3d269320b66b4b315f48e2848bbb33ceda2fad9c56dc271b6",
            "31988e498538aeb5f1d1407028371c26951b4c0755ed0930dceaa1dc32030a33",
        ),
    ),
    "WorkerPageHost.cpp": (
        "Services/WebContent/Worker/PageHost.cpp",
        (
            "893a8f04774b08a9f18846d09872225e1225687c4ec511d880cdb97f9af6b02f",
            "0df855d23b290fd28330d25f91abbbd21afa7b45947a623b2922f3c8fa765de1",
        ),
    ),
    "WorkerThread.cpp": (
        "Services/WebContent/Worker/WorkerThread.cpp",
        ("c7a72a73194d6113d51e3b37a9de41c1b3fefa4700fe87fa403980030b0383ff",),
    ),
    "WorkerHost.cpp": (
        "Services/WebContent/Worker/WorkerHost.cpp",
        ("89a292fe50d9740f18abc3558559baa813e261270762e3399d5fa2c6e3e518fa",),
    ),
}
PREFIX = '#include "loading/workers/Scope.h"\n'


def edits(name):
    if name in ("WorkerPageClient.cpp", "WorkerPageHost.cpp"):
        start = (
            "    auto started_thread = "
            + ("WebWorker::" if name == "WorkerPageClient.cpp" else "")
            + "start_dedicated_worker_thread(request.owner_token);\n"
        )
        publish = (
            "    client().async_register_dedicated_worker(m_id, move(request), move(started_thread.value().browser_end_of_worker_connection));"
            if name == "WorkerPageClient.cpp"
            else "    m_client.async_register_dedicated_worker(move(request), move(started_thread.value().browser_end_of_worker_connection));"
        )
        return PREFIX, [
            (
                start,
                "    auto firefly_admission = Firefly::Workers::admit(page(), request);\n"
                "    if (firefly_admission.is_error())\n        return {};\n" + start,
            ),
            (publish, "    firefly_admission.value().commit();\n" + publish),
        ]
    if name == "WorkerThread.cpp":
        return PREFIX + '#include "loading/workers/Fetch.h"\n', [
            (
                "    Core::EventLoop event_loop;\n    Web::Bindings::initialize_agent(agent_type);",
                "    Core::EventLoop event_loop;\n"
                "    Firefly::Workers::AgentScope firefly_scope(dedicated_worker_thread_link ? dedicated_worker_thread_link->owner_token() : 0);\n"
                "    Web::Bindings::initialize_agent(agent_type);\n"
                "    Firefly::WorkersFetch::enter();",
            ),
            (
                "    client->shut_down_agent();",
                "    Firefly::WorkersFetch::leave();\n    client->shut_down_agent();",
            ),
        ]
    if name == "WorkerHost.cpp":
        return PREFIX, [
            (
                "void WorkerHost::terminate()\n{\n",
                "void WorkerHost::terminate()\n{\n    Firefly::Workers::retire_current();\n",
            ),
            (
                "void WorkerHost::run_closing_steps()\n{\n",
                "void WorkerHost::run_closing_steps()\n{\n    Firefly::Workers::retire_current();\n",
            ),
            (
                "    // 12. Obtain script by switching on the value of options's type member:\n",
                "    if (!Firefly::Workers::bind_environment(inside_settings->id)) {\n"
                "        on_complete->function()(nullptr);\n        return;\n    }\n\n"
                "    // 12. Obtain script by switching on the value of options's type member:\n",
            ),
        ]
    raise ValueError("Unknown worker source")


def adapt(name, original):
    prefix, changes = edits(name)
    result = original
    for before, after in changes:
        if result.count(before) != 1 or after in result:
            raise ValueError(f"Missing, repeated or previously composed worker seam: {name}")
        result = result.replace(before, after, 1)
    return prefix + result


def reverse(name, composed):
    prefix, changes = edits(name)
    if not composed.startswith(prefix):
        raise ValueError("Missing worker composition prefix")
    original = composed.removeprefix(prefix)
    for before, after in reversed(changes):
        if original.count(after) != 1:
            raise ValueError("Missing or repeated worker journal entry")
        original = original.replace(after, before, 1)
    return original


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--upstream", required=True, type=Path)
    args = parser.parse_args()
    planned = {}
    for name, (relative, digests) in PINS.items():
        raw = (ROOT / "vendor/ladybird" / relative).read_bytes()
        if hashlib.sha256(raw).hexdigest() not in digests:
            raise SystemExit(f"Review pinned worker lifecycle source: {relative}")
        # Pin the pristine source while composing the reviewed patch stack used by the build.
        original = (args.upstream / relative).read_text()
        composed = adapt(name, original)
        assert reverse(name, composed) == original
        prefix, changes = edits(name)
        for before, _after in changes:
            for bad in (original.replace(before, "", 1), original + before, composed):
                try:
                    adapt(name, bad)
                except ValueError:
                    pass
                else:
                    raise AssertionError(f"Worker drift/duplicate/recurrence accepted: {name}")
        planned[name] = composed
    args.output.mkdir(parents=True, exist_ok=True)
    for name, composed in planned.items():
        path = args.output / name
        if not path.exists() or path.read_text() != composed:
            path.write_text(composed)
    print("PASS 4 pinned worker lifecycle sources: reversal, missing/duplicate/recurrence refusal")


if __name__ == "__main__":
    main()
