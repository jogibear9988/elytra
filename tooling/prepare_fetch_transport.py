#!/usr/bin/env python3
"""Compose Firefly's protocol and request policy at the pinned Fetch boundaries."""

import argparse
import hashlib
from pathlib import Path

import prepare_file_module_hook as file_modules

ROOT = Path(__file__).resolve().parents[1]
AGENT = "Libraries/LibWeb/Fetch/Fetching/AgentFetching.cpp"
EVENTS = "Libraries/LibWeb/Fetch/Fetching/FetchEventSink.cpp"
ENGINE_PREFIX = '#include "renderer-bridge/loading/FetchHooks.h"\n'
AGENT_PREFIX = (
    ENGINE_PREFIX
    + '#include "renderer-bridge/loading/protocol/Dispatch.h"\n'
    + '#include "renderer-bridge/loading/web-request/Gate.h"\n'
    + '#include "native/protocol/OriginPolicy.h"\n'
)
EVENT_PREFIX = '#include "renderer-bridge/loading/web-request/Gate.h"\n'
SCHEME = "    // 3. Switch on request’s current URL’s scheme and run the associated steps:\n"
FILE = "    // -> request’s current URL’s origin is same origin with request’s origin,"
CORS = "    if (!Infrastructure::is_http_or_https_scheme(request->current_url().scheme())\n"
RECURSIVE = "        ? get_response(fetch_params)\n"
MAIN = "        pending_response = get_response(*fetch_params);\n"
NETWORK = "NonnullRefPtr<PendingResponse> http_network_or_cache_fetch(Infrastructure::FetchParams const& fetch_params, IsAuthenticationFetch is_authentication_fetch, IsNewConnectionFetch is_new_connection_fetch)\n{\n"
HEAD = "        response->set_url_list(http_request->url_list());\n"
HEAD_CODE_START = "        // AD-HOC: The WebDriver BiDi response started steps run here, "
HEAD_CODE_END = (
    "\n    });\n\n    // 19. Return response.\n"
    "    // NOTE: Typically response’s body’s stream is still being enqueued to after returning."
)
CONTINUATION = """        Firefly::FetchHooks::headers(*fetch_params, response.release_nonnull(),
            [fetch_params, http_fetch_params, http_request, returned_pending_response, is_authentication_fetch, is_new_connection_fetch, include_credentials](NonnullRefPtr<Infrastructure::Response> response) {
"""
BIND = "    return Engine::InlineFetchExecutor::create(move(services), make<FetchEngine>(move(network_activity_observers), make<Engine::FetchEngineRecords::Agent>()));\n"
BIND_HOOK = """    static constexpr Firefly::FetchHooks::Hooks firefly_hooks {
        .dispatch = Firefly::ProtocolFetch::dispatch,
        .dispatch_file_interception = Firefly::ProtocolFetch::dispatch_file_interception,
        .is_cors_scheme = Firefly::Protocols::is_cors_scheme,
        .before = Firefly::WebRequestGate::before,
        .headers = Firefly::WebRequestGate::headers,
    };
    Firefly::FetchHooks::bind_inline_executor(firefly_hooks);
"""
END = "            controller->did_end_fetch();\n"
END_HOOK = "            Firefly::WebRequestGate::cancel(controller->token());\n"

ENGINE_EDITS = (
    (
        SCHEME,
        "    if (auto response = Firefly::FetchHooks::dispatch(fetch_params))\n"
        "        return response.release_nonnull();\n\n" + SCHEME,
    ),
    (
        FILE,
        "    if (auto response = Firefly::FetchHooks::dispatch_file_interception(fetch_params))\n"
        "        return response.release_nonnull();\n\n" + FILE,
    ),
    (
        CORS,
        CORS + "        && !Firefly::FetchHooks::is_cors_scheme(request->current_url().scheme())\n",
    ),
    (
        RECURSIVE,
        "        ? Firefly::FetchHooks::before(fetch_params, [params = NonnullRefPtr { fetch_params }] { return get_response(*params); })\n",
    ),
    (
        MAIN,
        "        pending_response = Firefly::FetchHooks::before(*fetch_params, [fetch_params] { return get_response(*fetch_params); });\n",
    ),
    (
        NETWORK,
        NETWORK + "    if (auto response = Firefly::FetchHooks::dispatch(fetch_params))\n"
        "        return response.release_nonnull();\n\n",
    ),
)


def engine_edits(original):
    if (
        original.count(HEAD) != 1
        or original.count(HEAD_CODE_START) != 1
        or original.count(HEAD_CODE_END) != 1
    ):
        raise ValueError("Review the HTTP response handover")
    prefix, rest = original.split(HEAD, 1)
    before_code, code = rest.split(HEAD_CODE_START, 1)
    if prefix.count(HEAD_CODE_END) or before_code != "\n":
        raise ValueError("Review the HTTP response handover position")
    body, _ = code.split(HEAD_CODE_END, 1)
    body = HEAD_CODE_START + body
    wrapped = CONTINUATION + "\n".join("    " + line if line else line for line in body.split("\n"))
    return (*ENGINE_EDITS, (body + HEAD_CODE_END, wrapped + "\n        });" + HEAD_CODE_END))


def compose(original, prefix, edits):
    if prefix in original:
        raise ValueError("Fetch source has already been adapted")
    output = original
    for old, new in edits:
        if output.count(old) != 1 or new in output:
            raise ValueError("Review the pinned Fetch source seam")
        output = output.replace(old, new, 1)

    reversed_output = output
    for old, new in reversed(edits):
        if reversed_output.count(new) != 1:
            raise ValueError("Fetch source composition is ambiguous")
        reversed_output = reversed_output.replace(new, old, 1)
    if reversed_output != original:
        raise ValueError("Fetch source composition changed upstream behavior outside its seams")
    return prefix + output


def read_source(root, path, *digests):
    source = (root / path).read_bytes()
    if hashlib.sha256(source).hexdigest() not in digests:
        raise ValueError(f"Review Fetch adapter drift in {path}")
    return source.decode()


def write(path, output):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_text() != output:
        path.write_text(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--upstream", type=Path, default=ROOT / "vendor/ladybird")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    # Both native entrances use the same executor as the agent's controller
    # registry. Treat changes here as an upstream threading contract review.
    for source in ("main.cpp", "Worker/WorkerThread.cpp"):
        entry = (args.upstream / "Services/WebContent" / source).read_text()
        if (
            entry.count(
                "agent.fetch_executor = Web::Fetch::Fetching::create_inline_fetch_executor(agent.network_activity_observers);"
            )
            != 1
        ):
            raise ValueError(f"Review the owner-thread Fetch executor in {source}")

    original = read_source(args.upstream, file_modules.SOURCE, file_modules.DIGEST)
    engine = file_modules.compose(original)
    units = (
        ("Fetching.cpp", engine, ENGINE_PREFIX, engine_edits(engine)),
        (
            "AgentFetching.cpp",
            read_source(
                args.upstream,
                AGENT,
                "94635dea8ef920d9ce13839b87185bb88291e73599ad7844c93d05cf6c2e921b",
                # 2ac1a9e62 adds the Accept header for the text destination.
                "85f9f9444d5241f40fcb681a65ade1951ccff97caa7932f1f9e1ca78200d2099",
                "25d91e3b19f4c3f6eb4321dddeaa239ce95b23087b53d3a8ca8456f300bd11dd",
            ),
            AGENT_PREFIX,
            ((BIND, BIND_HOOK + BIND),),
        ),
        (
            "FetchEventSink.cpp",
            read_source(
                args.upstream,
                EVENTS,
                "f06f137360e155dbaeb55ffaff2cbd75cc5ef2c9cc7daf7ccdabd0e467203948",
            ),
            EVENT_PREFIX,
            ((END, END + END_HOOK),),
        ),
    )
    for name, source, prefix, edits in units:
        output = compose(source, prefix, edits)
        for invalid in (
            output,
            *(source + old for old, _ in edits),
            *(source.replace(old, "") for old, _ in edits),
        ):
            try:
                compose(invalid, prefix, edits)
            except ValueError:
                continue
            raise AssertionError("Missing, duplicate or previously composed Fetch source accepted")
        write(args.output / name, output)
    print("PASS Fetch engine, agent, and terminal callback seams with exact source reversal")


if __name__ == "__main__":
    main()
