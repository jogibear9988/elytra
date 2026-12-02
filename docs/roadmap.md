# Delivery and documentation roadmap

This roadmap preserves the full product specification. Completed vertical slices
are recorded in [PROGRESS](PROGRESS.md); this page describes remaining deliverables.
A documented plan is not an implemented or tested API. No release dates are promised.

## Current measured foundation

Mite has a real LibJS CLI and selected Node-style modules, native I/O, timers,
streams/networking and crypto foundations on tested macOS ARM64 and a scoped
[Linux x64 runtime baseline](development/linux-build.md). Firefly has a native
macOS window/lifecycle/loading slice, isolated renderer defaults and a runnable pinned
Designer sample. Experimental relocated macOS bundles pass focused tests. Full callback publication, synchronous/port IPC, full preload/contextBridge compatibility, broad Node/Electron parity and complete native
Windows/Linux releases remain unfinished.

The [current support page](status.md) records exact tested sources and examples.
At 5735b91 native Linux/Windows Mite pass 74/73 suites. Firefly has scoped X11
app/screen/clipboard, native alias, portable build and archive/Designer acceptance.
New changes still require their own native gates. The published macOS Alpha 2 and later optimized Actions artifact are
separate deliverables. A Windows desktop/package remains the largest platform gap.

## Implementation sequence

| Priority | Deliverable | Evidence needed before declaring it usable |
| --- | --- | --- |
| First compatibility target | Code-OSS desktop on Firefly/Mite | Follow the [pinned VS Code blocker audit](compatibility/vscode.md): real bootstrap (default engine overlay refuses allowServiceWorkers; explicit local desktop/NLS/policy mode with optional capture disabled next reaches unimplemented session.defaultSession.webRequest.onBeforeRequest), binary/event/port IPC, workbench, workspace files, extension/utility processes and native service dependencies; no Electron/Node/V8 substitute |
| Current observed startup blocker | session.defaultSession.webRequest.onBeforeRequest; native utility/renderer port handoff | The local desktop/NLS graph reaches app.ready and now passes filesystem polling/events/canonical paths and net imports. Actual pinned IPC, file-watcher and wake-network components pass locally; main/utility HTTP transport is a tested stateless subset with session/proxy limits. Native legacy URL and WebCrypto randomness support the request graph. Modern protocol handlers, native policy/local IPC and document-bound permissions now pass their scoped local gates. Implement genuine authenticated request/frame filtering and transferred endpoints/auth, then verify a real workbench and workspace open/edit/save. Default engine adaptation still refuses unimplemented worker privileges; webviews/remote/display capture/engine caches remain disabled in the explicit local experiment; [capture deferral](guides/code-oss-adaptation.md#optional-display-capture-deferral) preserves the security filters. See the current [blocker audit](compatibility/vscode.md) and [API contracts](api/index.md). |
| Required renderer startup work | Actual custom resource protocols | The partial [protocol API](api/protocol.md) now publishes the native origin/trust table. Internal production-helper ESM/CSS/file loading passes locally. Default-session public file callbacks and automatic grants now pass local real-window acceptance. General Response handlers, partitions and additional privilege flags remain required. Local native crashReporter capture/recovery now passes; without the engine overlay the entry rejects Chromium enable-features; the opt-in overlay advances to unsupported protocol privilege allowServiceWorkers. Preserve origin, CORS/CSP and lifecycle boundaries |
| Now, driven by Code-OSS | Secure public preload/bridge/IPC and efficient files | Build on validated [invoke/handle IPC](api/ipc.md); renderer-to-main send events now have local macOS acceptance; main-to-preload send/listeners now also pass local macOS acceptance; bounded data callbacks now pass local native/public acceptance; 64 KiB realm-local binary copies now pass; trusted publication getters now pass locally; sandbox process metadata/additionalArguments now have local helper/reference acceptance; prioritize remaining preload/process events/metrics, trusted File path delivery/public bridge compatibility and native renderer/utility MessagePort handoff/streaming (main-realm pairs/transfers now have local [component acceptance](api/message-channel-main.md)) (native weak origin registry/input hook now passes component tests) (bounded HTML file selection now has native-view/helper acceptance); native preload zoom now has local viewport/DPR/reference acceptance (raw binary invoke/reply/send now passes local process acceptance) and bounded [file transport](guides/file-transfer.md), retaining sender/revocation/adversarial gates |
| Required platform work | Native Windows bring-up and requested Designer release | Actual native compiler/runtime results, Firefly window/process/sandbox tests, Designer acceptance, relocatable Windows package and successful required release jobs |
| Next, chosen from Code-OSS blockers | Required Node services for practical apps | Bootstrap imports, filesystem/watch/stream/process behavior and auxiliary hosts first; implement verified compatible native services and document engine-specific adaptation |
| Next, chosen from Code-OSS blockers | Practical Electron migration services | Required preload/window/protocol/session/dialog/menu services first, with Electron migration fixtures; broader example coverage follows |
| Next | Native Linux and platform-complete CI | Native builds/tests, renderer and process/security evidence, packages and launch acceptance on every required OS |
| Next | Real application compatibility | Broader locked npm packages, unmodified application entry points where possible, meaningful Designer feature coverage and recorded differences |
| Later, after current platform work | HTTP/2 and HTTP/3 in Mite's HTTP stack | Native protocol client/server slices, secure transport, independent interoperability and lifecycle/security tests; scope below |
| Before production claims | Distribution and operational maturity | Notices, signing/notarization, installer/update policy, release/upgrade tests, reproducibility and security review |

Upstream remains pinned and unmodified. Changes belong in our adapters/build files;
no Node, V8, Chromium or WSL runtime fallback is permitted by the specification.

Priority updated 2026-11-07 at the user's request: general compatibility work should
advance actual Code-OSS startup and developer workflows first. This does not remove
native Windows/Linux, Designer, security, packaging or documentation requirements.
The [Code-OSS milestones](compatibility/vscode.md#remaining-workbench-acceptance) distinguish
a running workbench from full workspace, extension and terminal acceptance.

## Planned HTTP/2 and HTTP/3

Requested 2026-11-07. This is future implementation work, below current Windows/
Linux desktop, Designer and distribution priorities. Today's HTTP/HTTPS/Fetch
implementation remains HTTP/1; neither HTTP/2 nor HTTP/3 is supported yet.

- **HTTP/2:** add a Node-compatible node:http2 client/server surface in vertical
  slices, including sessions/streams, multiplexing, headers/trailers, flow control,
  cancellation, stream/session errors and graceful shutdown. Use verified TLS/ALPN
  for secure HTTP/2 and explicitly document any unsupported cleartext mode.
- **HTTP/3:** add a native QUIC/TLS transport and HTTP/3 client/server support.
  Select a maintained, pinned implementation with preserved notices. Choose the
  public API against the then-current Node/standards baseline; do not invent a
  Node-compatible node:http3 promise before such a baseline is verified. Document
  UDP, certificate, connection lifecycle and platform requirements explicitly.
- **Shared HTTP consumers:** design the native transport boundary so Mite Fetch
  and eligible HTTP clients can reuse the new protocols with documented negotiation,
  pooling and fallback rules. Preserve current HTTP/1 behavior and public contracts;
  the node:http/node:https API must not silently become node:http2. Mite remains
  independent of Firefly/LibWeb, Node and V8. Renderer networking is a separate
  upstream integration concern.
- **Acceptance:** require real independent HTTP/2 and HTTP/3 peers on native
  macOS/Linux/Windows, protocol/version evidence, concurrent streams, pressure,
  cancellation, malformed inputs, bounded resources, TLS verification/refusal and
  shutdown. Compare HTTP/2 behavior against Node where applicable. Mark individual
  APIs/options partial until tested; unsupported modes must fail explicitly.

Choose dependencies and record an ADR when this work starts. Add detailed API
references and compatibility entries alongside each working slice; this roadmap
entry does not change current support status.

## Documentation sequence

The [Node/Electron baseline](reference/documentation-baseline.md) defines the expected
coverage. Maintain these workstreams alongside implementation:

| Workstream | Present documentation | Remaining depth |
| --- | --- | --- |
| Start and learn | Documentation home, source quickstart, concepts and task guides | More verified recipes as missing APIs become available; end-user installation guides only after packages pass |
| Mite reference | API overview, selected detailed entries and compatibility matrix | Dedicated pages for every implemented module/class and supported overload; event/error/ownership tables |
| Firefly reference | Overview and app/window/webContents entries | Full implemented event/option coverage, then validated public bridge and desktop service entries |
| Migration | Node/Electron audits and current blockers | More real app/package reports with exact versions, changes and measured outcomes |
| Security and operations | Current boundary guidance, troubleshooting, release/build guides | Complete public IPC threat model, permissions/navigation/session policies, diagnostics and update/recovery guidance |
| Versions | Reference pins, ADRs and compatibility states | Actual release notes, API change records and deprecation/migration policy as releases exist |

Documentation work must not make implementation checkboxes green. Proposed APIs may
be discussed as requirements; unsupported calls do not belong in runnable quickstarts.

## Updating the roadmap

For a coherent implementation commit, update its reference, relevant example/tests,
compatibility state and PROGRESS together. For documentation-only commits, record
what was researched, written, linked and executed; leave platform/API acceptance
claims unchanged unless new evidence was obtained.

## Remove temporary Code-OSS development workarounds

- [ ] Resolve and remove each behavior-changing workaround in the
  [adaptation inventory](development/code-oss-adaptations.md), retaining its reason,
  genuine framework replacement and acceptance requirement until removal is proven.
- [ ] Validate the upstream Code-OSS entry without those workarounds; separately
  disclose any unavoidable build-time integration or native-package replacement.
- [ ] Accept native menus, extension activation and workspace open/edit/save on
  the actual application before claiming practical VS Code support.
