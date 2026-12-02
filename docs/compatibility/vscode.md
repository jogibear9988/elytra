# VS Code / Code-OSS compatibility target

Status: **experimental**. The signed macOS ARM64 preview on Ladybird
`677f1ade2` passed the workbench fixture with the default Code-OSS title bar.
Broad desktop, extension and other-platform compatibility remain open.
See the [packaging and launch guide](../guides/code-oss-packaging.md).

## Current acceptance by workflow

| Workflow | Verified behavior and scope |
| --- | --- |
| Native macOS ARM64 workbench | The signed preview launches with the default title bar. The packaged test edits and saves an owned file, switches folders and opens a Bash terminal. |
| Workspace search and external edits | The refreshed macOS offscreen runtime finds files and text with include and exclude globs, persists a workspace setting and reloads an external atomic replacement. |
| Extensions | The refreshed macOS offscreen workbench discovers and runs the CommonJS fixture through the original extension host. General extension and language-server compatibility remain open. |
| Workspace tasks | The macOS offscreen workbench discovers a process task in `.vscode/tasks.json`. It reports exit code 19 and the parent verifies the file written from the task's workspace directory. |
| JSON language server | The original desktop extension passes local schema diagnostics, document symbols after an edit and independent save verification as a built-in in the sealed macOS ARM64 offscreen sample. Its server also passes direct stdio and Fork IPC checks. Cocoa archive and other-platform runtime verification remain open. |
| Linux x64 | The native watcher component tracks recursive changes and moved subtrees. The native packaged workbench is pending. |
| Windows x64 | The native watcher component passes file changes and snapshots. The complete desktop, sandbox and app packages are pending. |

The focused workbench test uses a fresh owned profile and a pinned Code-OSS
sample. See the [adaptation inventory](../guides/code-oss-adaptation.md) for
changes required by the local desktop profile. The implementation checkpoints
below retain the evidence and limitations of their individual runs.

## Local macOS launch on the refreshed Ladybird pin

The fixture used the pinned `6531648f` sample through the packaged Cocoa
Launcher. It switched folders in the same window and checked the IPv4-first
DNS startup flag and effective lookup order in both CommonJS extension hosts.
It saved an edit and verified the bytes from the parent test process. A real
Bash terminal exited with status 17, and three timed checks confirmed the
extension host's parent stayed alive. Firefly exited normally with all
observed child processes gone. The macOS release gate exercises the default
title bar from the extracted archive.

On an earlier signed preview at `f9acbe91`, the native menu's
**File → Open Folder…** action opened the Cocoa picker and made the selected
folder the active Explorer workspace. That manual check used the native
title-bar profile. The latest default-title fixture changes folders through
the public VS Code API.

A later macOS ARM64 offscreen run exercised filename and text search in the
second folder. The original workspace API returned the Unicode filename and
the exact test text with its include and exclude globs applied. The CommonJS
extension also edited and saved the file and passed the timed parent-liveness
checks. The app exited normally and all observed child processes stopped.
The hosted release jobs have yet to run this expanded fixture.

The refreshed macOS ARM64 offscreen renderer also persisted a workspace
setting through the configuration API. The sealed sample uses Mite's native
recursive file events through the original Parcel watcher wrapper. An
independent parent verified the settings file and the original editor save,
then atomically replaced the open file. The editor reported the new clean
contents through the original document API. The native Windows watcher
component passed file changes and snapshot checks. The native Linux
component passed the same checks and verified that recursive watches track
subtrees moved into and out of the workspace. Full hosted workbench checks and
long-running watcher coverage remain open. [Windows component run](https://github.com/jogibear9988/elytra/actions/runs/46839045995) · [Linux component run](https://github.com/jogibear9988/elytra/actions/runs/46841081030)

## Visible macOS launch checkpoint (2026-11-17)

An actual Cocoa launch (PID2398) displays the Welcome workbench, Explorer/Search/
Source Control/Run/Extensions selectors, title actions and native application menu
bar. CUA verifies the real vscode-file workbench URL; the app is left running for
user inspection. This launch uses opt-in scalar diagnostics, the existing explicit
local-desktop adaptations and the ordinary profile, without an injected test
extension. No application-source changes were added for this launch.

The relocated macOS preview bundle also displayed Welcome through its native
Launcher using the separate [native title-bar profile](../guides/code-oss-packaging.md#open-the-macos-preview).
That bundle uses the preceding SDK. Its default profile stopped at the
unsupported `BrowserWindow.titleBarOverlay` option. A separate automated Cocoa
run on the same bundle passed the CommonJS editor, terminal and parent-liveness
workflow with 16 observed processes stopped and zero cleanup signals.

The preceding Cocoa attempts reached a webRequest canceled/retired error. A
same-profile offscreen launch proceeds without those rejections. Diagnostics
identify policy replacement and navigation-authority refusal, but do not yet prove
which is primary; an old-epoch request can also fail the navigation check. The
successful retry does not establish reliable startup. Track this intermittent
startup race before claiming general desktop acceptance. Native Services startup
was separately repaired by reusing the exact AppKit provider; menu command/input
and broad interactive workflows remain unaccepted.

## Controlled Code-OSS terminal result

A local macOS offscreen run with `FIREFLY_IPC_BYTES_DIAGNOSTIC=1` now passes the
original CommonJS extension activation/commands/open-edit-save workflow AND real
terminal creation. It obtains Bash PID 70351 through the original PTY host,
authenticates native birth/UID/exact executable/owned-tree identity, sends printf
through `Terminal.sendText`, observes terminal exit 17 and independently verifies
the physical terminal-output bytes in Python. Main exits 0; all 15 observed native
processes are independently absent and cleanup sends zero signals.

Terminal-output SHA-256:
`416a3fc023adf8f1ead2c9fd75ec57f6ce4dec1cdc271d6492593b3e61d491df`.
Editor-output SHA-256:
`4077386fa9fddf27feeab8e86fb0fc3645ee636c8c12d244c8b3dc4a621cfee6`.
Stage SHA-256:
`f695517d6ddf8bd8d6cdc3c94903beac84549ecfafba390b625eaba49b520573`.
Evidence: `build/codeoss-pty-admission-diagnostic-{acceptance.log,evidence.json,workbench.log}`.

A subsequent local macOS offscreen run **without the diagnostic flag** passes
both workflows after bounded queued attachment admission. It authenticates Bash
PID 74547; main exits 0, all 14 observed native processes are independently absent
and cleanup sends zero signals. Terminal SHA-256:
`ec081f8801c32b9b8ad3fb4d5f7cb9e796ffc415b07aeef46689cb55e152b163`;
editor SHA-256:
`02248aa5ab28eec5dfd835ef833e2c60422794f2e0630249b6bf85f1f74a410c`.
The stage digest is unchanged. Evidence:
`build/codeoss-queued-port-{acceptance.log,evidence.json,workbench.log}`.
The mixed renderer-port regression also passes full active-window handoff,
finite backlog refusal/recovery and old-window cancellation, without increasing
quotas. See [ADR 0206](../architecture/0206-queued-renderer-port-attachments.md).
Visible rendering/input, fresh platforms and broader load/failure coverage remain
unaccepted. The diagnostic checkpoint above retains its original run scope.

A subsequent native-stdio Release rebuild repeats the non-diagnostic real
CommonJS editor/terminal workflow successfully (Bash PID 79529, main exit 0).
All 15 observed native process identities are independently absent after two
helper cleanup signals. This run proves the controlled workflow, not natural
helper teardown. Terminal SHA-256:
`7d1b1876f9ac9f207a0d4bc39c7d4df2ddd0a3b6c7624108fea0673046b09deb`;
editor SHA-256:
`4243d6c29145a57c85b19a5c54c23668eda606a3fa81d5263e5f18f707912ab1`.
The reused stage digest is unchanged. Evidence:
`build/codeoss-native-stdio-{acceptance.log,evidence.json,workbench.log}`.

The latest native-process-signals rebuild adds a longer non-diagnostic controlled
run: three 1100 ms extension continuations each check the real native parent with
signal zero, execute the original registered command and verify the saved editor.
The real Bash terminal then passes sendText/exit17 (PID 82036). Main exits 0; all
15 observed native identities are independently absent, with zero cleanup signals.
This establishes this timed continuation, not every internal timer or general
long-running stability. Terminal SHA-256:
`41571b2d5f2ed43ec6e725f556504b47c377cbaad032eadab8ec76abd929ac75`;
editor SHA-256:
`9513eef516fa89e320f647344bbe55cdaa44ac0c06acc9aa2a8edbe123648640`.
Stage digest unchanged. Evidence:
`build/codeoss-parent-liveness-{acceptance.log,evidence.json,workbench.log}`.

After the physical control-reserve rebuild, the same non-diagnostic parent-liveness,
editor and real terminal workflow passes again (Bash PID 86056). Main exits 0;
all 14 observed native identities are independently absent, with zero cleanup
signals. The separate native pressure probe and actual renderer-port/binding
batches also pass; this is scoped regression evidence, not arbitrary-load or
visible-desktop acceptance. Terminal SHA-256:
`57a0ce3411d9298d58ae715d412128e55c46a6e3696574a5841d3dab45638f24`;
editor SHA-256:
`46090729b4b8ec4087b82d2510df7e233dd54d59fa9f88f159c900545c2588a0`.
Stage digest unchanged. Evidence:
`build/codeoss-physical-control-{acceptance.log,evidence.json,workbench.log}`.


The checkpoints below preserve their earlier source/run scope.

Updated 2026-11-17. The actual regular `--extensionDevelopmentPath` /
`--extensionTestsPath` workflow now passes using the real `vscode` API: original
scanner discovery, one extension activation, command registration/invocation,
`workspace.openTextDocument`, `window.showTextDocument`, `WorkspaceEdit`, model
coherence/dirty state and save. The extension host AND an independent Python
parent verify the physical saved bytes. The latest CommonJS run also verifies the
original Module interceptor with nested/repeated require('vscode'). The final
binary's CJS repeat exits 0; the harness immediately sends two authenticated
helper-cleanup signals, and all 13 observed native processes are independently
confirmed absent. The preceding SDK binary's ESM
control passes with exit 0 and two helper-cleanup signals before all 12 observed
processes are absent. Earlier CJS/ESM predecessors had zero-cleanup runs; these
must not replace the final binary's teardown evidence. Full natural helper teardown
was not established by those preceding runs; immediate harness cleanup is not itself a demonstrated leak or
runtime failure.
The accepted extension host reports genuine Mite identity. This is a controlled
API/editing acceptance result without visible desktop input, not every extension,
painting, terminal or user-workspace workflow.

Compact evidence: `build/codeoss-data-module-evidence.json`,
`build/codeoss-data-module-workbench.log` and `build/codeoss-data-module-acceptance.log`
in the active review worktree. It uses the one reused diagnostic stage, original
60 packaged static extensions and the documented 30-file/6-package adaptations.
The source/runtime manifests and exact fixture checks define the accepted scope.
Current CJS evidence is `build/codeoss-commonjs-{acceptance.log,evidence.json,workbench.log}`;
the saved file SHA-256 is
`9cec19ed5d8e80b0de57bbd7ddc4cb7df2aedd5831784b11177cc8d6ac24b439`.
The ESM repeat is separately recorded in
`build/codeoss-commonjs-esm-{evidence.json,workbench.log,control.log}`.

The standalone runtime now supplies real workers, async contexts, querystring,
TTY queries, HTTP/TLS Agents, native process.title and bounded structuredClone.
The unchanged pinned xterm headless component passes actual asynchronous ANSI
parsing, buffer inspection, reset and disposal under Mite. These component gates
do not establish an integrated PTY or terminal UI.

The real [native PTY backend](../api/pty.md) now separately passes six shared
Node/node-pty/Mite groups and binary/GC/shutdown controls, repeated in rebuilt
Firefly-as-Node. The first actual Code-OSS terminal attempt fails before its
PID/output gates because the original PTY-host starter requests unsupported
implicit development inspector flags. CA-31 now discloses and omits only that
default in the verified local LibJS profile; explicit debugging remains an error.
Its 32-case source/policy controls pass. A post-guard run reaches a genuine native
shell PID, but the strict executable gate correctly refuses macOS `/bin/sh`'s
actual Bash target. A repeat requesting explicit Bash without user startup files
creates the PTY host but times out before terminal-ready PID/output. Actual
terminal use was not accepted by those earlier attempts. The subsequent controlled
diagnostic milestone above passes, while under-load contention remains open. See [ADR 0205](../architecture/0205-code-oss-pty-inspector-policy.md).

The scanner stall is resolved in the latest offscreen run: all 60 packaged system
extensions and their NLS files are read, and the original scanner reports
`Scanned system extensions: 60`. A bounded main-to-renderer event FIFO preserves
the existing active ACK window instead of refusing normal response bursts.
The standalone filesystem controls, full native outgoing-event gate and shared
Electron reference pass. No Code-OSS behavior workaround is needed for this fix.

The native DATA transport now supports bounded fragmentation up to a 1 MiB
encoded graph, covering the previously measured 170,933-byte message. Actual
512 KiB utility duplex and principal-DOM/main/utility round-trip gates pass with
aliases, byte-exact independent snapshots, delayed start and ordered close.
Malformed/replayed offsets, quotas and fixed partial deadlines pass the native
protocol probe. Initial attachment payloads remain single-frame and reject an
unsupported graph before detaching its source ports.

The instrumented application run now completes ordinary navigation handoff and
adoption, native document preparation and SDK population. The selected renderer
binds document IPC, restores Workbench lifecycle 3/4, scans all 60 extensions and
passes the previous large-port failure: four native fragment control frames are
observed with no capture/frame refusals. The extension host remains alive.

The standalone runtime now implements a real [WebSocket client](../api/websocket.md)
over native HTTP101, TCP/TLS, entropy and UTF-8 validation. Independent raw TCP/TLS
peers and Node differential controls pass locally. In the next actual offscreen
Code-OSS run (`codeoss-websocket-start.log`), the window reports ready, SharedProcess
reports IPC/overall ready, Workbench reaches lifecycle 3/4 and scans 60 system
extensions, and the local extension host starts. The former
`originalWebSocket.prototype` failure does not recur during the observation.
That removes the observed missing-global failure; absence of that error alone
is not evidence of completed extension activation or a usable editor.

The original source gives “Started local extension host” a narrower meaning than
extension readiness. `extensionHostProcess.js` sends `MessageType.Initialized`
after receiving init data, before constructing `ExtensionHostMain` and calling
`extensionService.initialize()`. The later barriers still require API/interceptor
installation, configuration and proxy initialization, workspace initialization,
and the extension-start request before eager activation. The handshake alone
does not establish that those barriers opened.

Earlier runs lacked readiness traces because the original `spdlogLog.js`
caught native logger creation failures and buffered later messages. The staged
sample now gives that original consumer a file logger backed by Mite.
The [logging contract](../guides/code-oss-packaging.md#inputs-and-build)
describes the supported formats and rotation.

The earlier loader gaps now have genuine native replacements. The original
`NodeModuleRequireInterceptor` patches the live Module._load/resolver path;
Module instances, native cache/cycles and actual lookup paths participate in those
calls. The ESM interceptor loads its generated data:text/javascript;base64 source
as a real LibJS module. Five Node/Mite/embedding/Firefly CommonJS differential
groups pass with actual GC, and the controlled original CommonJS extension workflow
passes nested/repeated requires, activation, command and document edit/save.
This is no longer an import-only constructor or assigned-field claim. See
[CommonJS dispatch](../api/module.md#module-constructor-and-commonjs-dispatch) and
[ADR 0203](../architecture/0203-commonjs-module-interception.md).

The [background scheduling API](../api/web-contents.md#background-throttling)
passes offscreen page-visibility and animation-frame tests. The sealed macOS
Code-OSS workbench also passes the CommonJS extension workflow with this API. The
[always-on-top method](../api/browser-window.md#always-on-top-windows) passes
the native offscreen window test. The macOS Services menu remains unavailable
in the offscreen frontend.
AgentHost also reports an unavailable provider session catalog; do not confuse
that application/provider limitation with successful editor acceptance. Determine
the next causal initialization blocker from real host/renderer state. Custom
Undici dispatcher/proxy/certificate policy must still be genuinely supported or
fail explicitly, never silently ignored. The direct WebSocket slice rejects it.

The dedicated browser-worker bridge is now implemented in the framework. Six
actual macOS offscreen groups pass Blob module startup, same-origin custom imports,
HTTP/header policy, nested workers and revocation after worker/parent termination
or navigation. Existing protocol/CORS/stream controls still pass. The next normal
Code-OSS observation (`codeoss-worker-fetch-start.log`) reaches Workbench 3/4,
starts the local extension host and scans 60 system extensions; the former Blob
script failure is not observed during that run. That absence is not a positive
Code-OSS worker-service, activation or editor acceptance result. See
[ADR 0200](../architecture/0200-authenticated-worker-fetch.md).

The regular ESM development-extension/test fixture now passes the former CA-17
mode restriction using genuine runtime support. Mite implements native synchronous
[--expose-gc](../api/cli.md#native-garbage-collection); utilityProcess validates and
preserves that flag in the actual child. The adaptation pairs original local
paths with structured file URIs, keeps GC in the exact test execArgv list, and
still refuses requested inspector/profiler/V8 settings. Thirty actual Node/Mite
CLI controls, native Firefly utility lifecycle/port/GC checks and 40 policy
scenarios in each runtime pass locally.

The first regular test after native GC reached the eager-activation barrier and
failed on the original `vscode` ESM hook's standard base64 data URL. Mite now loads
those URLs as genuine [JavaScript/JSON modules](../api/data-modules.md), retaining
actual registry-export identity and resolution hooks. It adds no Code-OSS-specific
module or fake API. The next unchanged test passes the complete controlled
activation/command/editor/save workflow described above. The newer CommonJS
fixture independently accepts the original interceptor path too. Broad native-addon
extension compatibility, visible Cocoa, PTY and fresh platform acceptance remain
open.

The previous early navigation stall is not reproduced under these observations;
no behavioral fix is claimed. Keep it tracked until a diagnostic-free startup is
accepted. Phase markers are default-off, bounded fixed labels/scalars and added
through exact reversible owned source adaptation. Evidence:
`codeoss-navigation-phases-start.log`, `navigation-phase-source-controls.log` and
`navigation-phase-diagnostics-build.log` in the active review build directory.
CA-29 scanner observations remain removed. The original scanner is used, all six
package adapters/static resources remain verified and compiler orphan guards are
unchanged.

The reused diagnostic package contains 60 original static built-in extensions
(558 files / 7,673,634 bytes) with verified source hashes and independent resource
ownership. Another 35 source extensions require build outputs; three product
VSIXs are not downloaded. The partial static scan is verified; activation remains unverified. See the
[built-in extension guide](../development/code-oss-builtin-extensions.md).

Native binding gaps remain visible. Cocoa-only Services/native-handle refusal in
the offscreen frontend is not a Cocoa menu acceptance result. Native menu
interaction, arbitrary/repeated user extension and workspace workflows, integrated
terminal/PTY and Linux/Windows desktop operation remain unaccepted. The controlled
activation/open-edit-save checks above do not certify these broader workflows. A real Cocoa
editor run is required after the remaining startup/lifetime blockers are fixed.

Temporary Code-OSS changes are permitted for development, with their reasons and
removal requirements tracked in the [adaptation TODO inventory](../development/code-oss-adaptations.md).
The final target is to replace behavior-changing workarounds with genuine framework
support; an adapted diagnostic run is not evidence of unchanged Code-OSS support.


## Earlier checkpoints

Updated 2026-11-11. The actual pinned Code-OSS desktop entry now creates its
renderer, resolves the complete English window configuration through native IPC
and imports the real Workbench graph. The latest offscreen diagnostic observes
5,261 fetched module targets (including 395 Blob-backed CSS loader modules), no
missing/loading/parse-error entries and linked central Workbench records. This is
module loading/linking evidence, not an accepted editor window or editing workflow.

The source-parent contextBridge method binding is now implemented and the actual
entry reaches workbench#open and Renderer->SharedProcess#connect. Local URI-provider
factories can now be constructed; actual remote-resource operations still fail
explicitly. Initial main-to-utility native port transfer now passes a real process fixture.
The native renderer/DOM handoff now passes a focused offscreen fixture, including
utility-to-renderer relay through real principal-realm DOM MessagePorts. The actual
entry forks the shared process and file watcher, and now logs
`Renderer->UtilityProcess#createWorkerChannel: connection established`.
The implicit SharedProcess inspector defaults are explicitly omitted only in the
pinned local LibJS adaptation; user-requested inspector flags still fail.

This is progress beyond the earlier renderer-port refusal, not an accepted editor.
The contextBridge binary ceiling now matches application IPC at 1 MiB, and the
pinned deviceid package uses genuine asynchronous uuid14 and native file storage.
A bounded renderer FIFO now retains startup bursts before native admission. The
next actual run has no contextBridge failures and reaches configuration reads and
menu construction. Menu accelerators/roles and a native Dock menu are implemented but await Cocoa
interaction acceptance. Mutable result copies now pass saved-splash startup, and
the real AgentHost child now reaches missing node:async_hooks, and the extension
child reaches missing node:querystring in undici. Main and renderer both report
SharedProcess connection established; complete service readiness,
window-ready and open/edit/save remain unaccepted.

The former graph hang was caused by empty JavaScript responses completing before
asynchronous request-header authorization. The adapter now retains those pending
responses until approval and releases Client slots explicitly. Actual Code-OSS
passes the old 22-module wait; a focused native test covers zero-length GET/HEAD,
delayed allow/deny, GC, EOF and exact completion accounting. Native request policy
and protocol fetches queue behind bounded active slots rather than rejecting the
large import graph. See [webRequest](../api/web-request.md) and
[protocol](../api/protocol.md) for the limits.

The local source experiment uses exact reversible pinned transformations, real
renderer assets/NLS and explicit native policy-watcher, keymap and SQLite package
adapters. Optional utility authentication forwarding is explicitly disabled and
disclosed in this local mode; it is not implemented. No-session utilities have an
independent network context and can coexist with main default-session filters.
Utility session selection and authentication forwarding remain required work.
Component port acceptance and an actual watcher connection do not establish
complete SharedProcess readiness.

Continued startup diagnosis uses the explicit test-only offscreen frontend without
stealing desktop focus. That mode omits optional acceptFirstMouse and declares
desktopAccepted:false. A real Cocoa editor run is still required at the Workbench
milestone; native Linux/Windows desktop and packaged Code-OSS acceptance remain
unverified. No workspace open/edit/save, extensions or developer workflow is
accepted. Progress and compact evidence names are recorded in
[PROGRESS](../PROGRESS.md) and the [local desktop guide](../architecture/0149-code-oss-local-desktop.md).

The earlier checkpoints below describe their original observations; they are not
the current first startup blocker. Running Monaco in Designer is separate evidence.

Updated 2026-11-09. Without the new local desktop opt-in, the real prepared entry
passes the simple custom-protocol CORS privilege and stops at allowServiceWorkers. This is not just a missing flag:
At Ladybird `d0555f431`, `ServiceWorkerContainer::start_register()` still
requires HTTP(S). For an eligible script, `Job.cpp` fetches it and then rejects
the unimplemented **Run Service Worker** step before installation. This
blocks the HTTP(S) OPFS worker tests independently of Code-OSS's custom
scheme. The `vscode-webview` case additionally needs registration for that
scheme and session-scoped routing of requests and messages from its worker.
The worker must be able to receive events after the creator document exits.
[Service Workers lifecycle](https://w3c.github.io/ServiceWorker/#service-worker-lifetime)

The Code-OSS main registration requests allowServiceWorkers specifically for
vscode-webview, codeCache for vscode-webview and vscode-file, and secure/fetch/CORS
on its nonstandard remote resource schemes. These are separate unresolved contracts.
The engine overlay alone removes none of them. Do not treat the current simple
CORS slice as support for all these scheme declarations.

Prioritize these concrete outcomes:

1. **Unblock main startup honestly.** Audit whether the first local workbench can
   explicitly defer webviews/remote resources and engine-specific caches. Any such
   mode must be a separately documented opt-in application adaptation with visible
   limitations, preserved ordinary Electron behavior and refusal of unavailable
   features. The [local desktop experiment](../guides/code-oss-adaptation.md#experimental-local-desktop)
   is now implemented and locally policy-tested. With both build and runtime opt-ins,
   the actual entry import completes and app ready is observed; asynchronous startup
   loads the generated English catalog and passes actual zlib/assert imports, then
   passes readline, MessageChannelMain, utilityProcess, safeStorage, WebContentsView and webContents imports, then reaches
   webRequest.onBeforeRequest after native policy adaptation, real local IPC, document-bound permission registration and explicit optional display-capture deferral. The local real-file tests consume 30,000 lines; the actual OS-release
   macOS branch passes, while native Linux file-branch acceptance remains open.
   Compression, CLI assertions and the actual MessagePort Protocol now pass component
   probes. The real LibJS utility fork/parentPort payload implementation has six native
   boundary tests; local public Firefly/Electron acceptance now passes. Actual Code-OSS utility execution
   remains untested. Native port handoff and authentication forwarding remain
   unsupported; this is not a workbench launch.
2. **Build independent startup prerequisites now.** The pinned mainImpl next uses
   getPreferredSystemLanguages before readiness, getSystemLocale after readiness
   and getLocale for NLS. The [native locale slice](../api/app-locale.md) now passes
   local macOS native/public-host acceptance, including independent regional/UI/
   application preferences. Fresh Linux and full NLS execution remain unverified.
   Continue other demanded main/IPC prerequisites while the worker architecture is assessed.
   Continue the actual entry after each resolved blocker instead of implementing
   unrelated Electron examples.
3. **Connect the real workbench.** Build on the locally tested main-realm
   [MessageChannelMain ownership core](../api/message-channel-main.md). Code-OSS next
   requires native utility/renderer port transfer, including event.ports, beyond the
   new [utility payload channel](../api/utility-process.md). Local Firefly/Electron public lifecycle and payload gates now pass;
   Code-OSS utility execution/authentication forwarding remain unaccepted.
   Main-only pairs and copied payloads cannot supply those endpoint handoffs.
   Preserve native endpoint/process/document identity, revocation and bounded binary
   data, then complete file protocol/interception and demanded window services.
   Require a real editor opening/editing/saving a local file before declaring the
   first workbench milestone accepted.
4. **Complete developer workflows.** Add extension/shared/PTY hosts, watching,
   terminal/Git/tasks and webviews with their actual worker/resource requirements.
   A limited first workbench must keep these missing features explicit. Require
   the same workflow evidence separately for native packaged platforms.

The pinned webview HTML has a disableServiceWorker option, but that alone is not a
resource-loading fallback: it also skips the worker's host-resource messaging path.
No usable webview fallback or working adapted workbench has been established. The
local desktop experiment rejects webview creation instead of claiming a fallback.

Source evidence is the pinned Code-OSS mainImpl.ts, webviewElement.ts,
pre/index.html and pre/service-worker.js, and the pinned Ladybird
Libraries/LibWeb/ServiceWorker/{ServiceWorkerContainer,Job}.cpp. This paragraph is
source inspection; no new service-worker execution test or workbench launch is
claimed. HTTP/2/3, website polish and unrelated example breadth remain lower priority.


## Reproducible native-titlebar diagnostic profile

The probe-only --native-title-bar option selects Code-OSS's own native-titlebar
setting in a fresh isolated profile:

```sh
ELYTRA_CODE_OSS_LOCAL_DESKTOP=1 ELYTRA_CODE_OSS_OBSERVE_MS=15000 \
  build/renderer/bin/firefly --electron-compat tooling/code_oss/probe.mjs \
  build/code-oss-capture-final --native-title-bar --firefly-ready --force-cpu-painting
```

The probe prints the owned user-data and extensions directories and retains them
for inspection. It never edits caller settings or extension directories. Explicit
--user-data-dir/--extensions-dir conflicts reject before creating a profile. The
probe consumes its flag and inserts owned application options before a -- argument
boundary; literal file arguments after that boundary are preserved. Without the
flag, caller arguments and profile selection remain unchanged.

This profile bypasses Code-OSS's optional custom chrome configuration; it does not
implement Window Controls Overlay. The recorded diagnostic profile and all probe
completion records explicitly keep workbenchAccepted:false. The original
diagnostic run reached webRequest.onBeforeSendHeaders. The later
native Launcher result above uses the sealed package and has its own evidence.
Use the runtime and compiled tree paths appropriate to your local build.

## Audited reference

Inspect Microsoft Code-OSS commit
[6531648f5ace8b77ae799262bdc97bf048461938](https://github.com/microsoft/vscode/tree/6531648f5ace8b77ae799262bdc97bf048461938),
whose package manifest identifies development version 1.146.0 and Electron 43.8.6.
Keep this application reference separate from Elytra's Electron 45.2.3 API oracle.
Do not silently move the application baseline when comparing results.

The target is the desktop Code-OSS application running on Firefly/Mite/LibWeb,
including practical editor, filesystem, extension and terminal workflows. A web
editor demonstration, Node-based server or Electron subprocess is not acceptance.
Mite must still embed LibJS without Node/V8, and remain independent of LibWeb.
Any required application/runtime adaptation must be isolated and recorded; no
claim that Microsoft's distributed VS Code binary or every extension runs follows
from a future Code-OSS test.

## Original compatibility audit

This table records the initial implementation gates and the component evidence
available at that stage. See [current acceptance](#current-acceptance-by-workflow)
for the later integrated workbench results.

| Area | Observed upstream dependency | Elytra gap and required proof |
| --- | --- | --- |
| Native environment identity | common/platform and common/process recognize native execution through versions.node | Explicit pinned source overlay also recognizes truthful versions.mite. Actual upstream modules, locale/env/cwd/timer checks and unadapted negative control pass locally on macOS; desktop/Electron detection remains open. [Adaptation guide](../guides/code-oss-adaptation.md) |
| Earliest runtime bootstrap | main imports nodeCompileCache, whose static imports include node:module compile-cache APIs and node:v8 | Explicit --libjs-cache application overlay preserves ordinary upstream startup logic while disabling V8 caches and rejecting generation/measurements/waits. Actual cache branches pass locally; real full-source main.ts reaches mainImpl then standalone-Mite original-fs host-boundary failure. No desktop launch; public Node cache/V8 APIs remain absent. [Policy](../architecture/0106-code-oss-libjs-cache-policy.md) |
| Shared Node bootstrap | bootstrap-node imports createRequire, registers SIGPIPE and sets cwd; exports portable configuration | Actual pinned module evaluates locally on macOS after type erasure in Node and Mite, including SIGPIPE/cwd and portable configuration. Source-mode gate only; exported loader hooks/global-search and packaged ASAR customization remain unverified/unsupported |
| Main process startup | Actual pinned desktop entry and production dependencies | Default engine adaptation still rejects allowServiceWorkers. The explicit local desktop mode with --nls completes the entry import, observes app ready, loads matching English catalogs and passes zlib/assert/readline/MessageChannelMain/utilityProcess/safeStorage/WebContentsView/webContents imports. With the explicit policy package adapter, it passes local IPC and document-bound permission registration, then reaches webRequest.onBeforeRequest after explicit optional display-capture deferral; both unchanged policy consumers have genuine macOS initialization acceptance. Actual component gates pass locally; the real utility fork/parentPort payload source has six native boundary tests with local public Firefly/Electron acceptance passing. Actual shared-process/watcher children now fork and the watcher renderer channel connects; complete services and workbench/open-edit-save remain unaccepted. Native utility/renderer handoff has focused macOS offscreen acceptance; authentication forwarding remains unsupported |
| Locale/NLS prerequisites | mainImpl reads preferred system languages before ready, then regional/app locale | Native getPreferredSystemLanguages/getLocaleCountryCode and ready-guarded getSystemLocale/getLocale now pass local macOS no-window host/native tests with distinct Foundation/UI/application settings. The explicit local desktop/NLS adaptation now loads its generated English catalog and passes protocol and native policy package resolution with the explicit adapter and passes local IPC and permission registration before webRequest.onBeforeRequest with optional capture explicitly disabled; the default engine-only path still refuses allowServiceWorkers. Translated/full NLS workflow and fresh Linux acceptance remain unverified. [Contract](../api/app-locale.md) |
| Custom resource origins | mainImpl registers vscode-webview/vscode-file and remote resource schemes; protocolMainService serves authorized files and blocks direct file access | Internal actual LibURL/LibWebCommon custom origin/trust foundation passes local native tests; helpers remain empty by default; native parent/owned-helper configuration before bootstrap now passes local headless tests. Rust/native/DOM origin extraction now shares the canonical native policy, with strict local macOS and 1d033fe hosted Linux headless acceptance. Public [origin registration](../api/protocol.md) now passes local main/LibJS gates, and internal production-helper ESM/CSS/file loading passes. Public default-session file callbacks and automatic grants now load real custom windows/resources locally. Modern Response handlers, main net.fetch dispatch and genuine file interception now pass locally; broader parsing, partitions and additional privileges remain required. [ADR 0113](../architecture/0113-shared-rust-origin-policy.md) |
| Preload and messaging | Preload uses send/invoke/on/once/removeListener, webFrame zoom, webUtils and port handoff | Bounded invoke/handle and renderer-to-main send/on events now have local macOS acceptance; main factory policy also passes Node/Mite and a real Electron positive send reference passes. Main-to-preload send/listener methods now also pass local macOS acceptance and the positive Electron reference, with real stalled-peer timeout retirement/reload. The bounded document-callback bridge now passes local native/production-helper tests (data payloads, identity, reentry and Promises); native IPC events now cross with the exact private sender module replaced by an empty object, and individual raw methods stay blocked. The bounded 1 MiB contextBridge binary copy subset now passes local native and production-helper acceptance; the native raw process path now passes local early invoke/binary reply/bidirectional send, view geometry and reload acceptance, with bounded admission and history ordering. Native handle handoff checks epoch/document/PID and rejects unknown-realm/wrong-document/duplicate handoffs. Own trusted source publication getters now pass native and production-helper tests, including the metadata getter shape used here; restricted native sandbox process metadata and additionalArguments now have local helper/reference acceptance, including the argv/config IPC/userEnv merge shape. Native utility/renderer handoff now passes focused offscreen acceptance. Need the remaining full preload graph, process events/metrics and file access semantics (a bounded native HTML file-picker now passes local native-view/helper acceptance, but actual native path delivery and File bridge passage remain missing; a weak File/document registry, input hook and one-shot Page/input request guard now pass local native component tests); native webFrame factor/level zoom now has local helper/layout/reference acceptance, with revocation/sender checks |
| Binary channel protocol | Code-OSS MessagePort Protocol sends Uint8Array-backed VSBuffer messages | The [main-realm MessageChannelMain core](../api/message-channel-main.md) now passes real Firefly/Electron start/FIFO/snapshot/binary/ownership-transfer/close tests and native codec/GC bounds. The unchanged Code-OSS Protocol and once helper pass locally on public ports. Port graphs, application IPC and contextBridge capture at most 1 MiB distinct backing storage. Native port DATA now fragments encoded graphs up to 1 MiB across bounded 128 KiB physical frames. Real local 512 KiB utility/DOM relay gates pass; initial attachment payloads remain single-frame. Genuine main/utility-to-principal DOM handoff now passes focused macOS offscreen acceptance. Larger-file transport, reverse/nested transfer and full clone types remain missing; component acceptance does not establish a connected workbench |
| Workspace files | Disk provider channel includes open/read/write/readFile/readFileStream/watch and cancellation | The pinned macOS ARM64 offscreen fixture passes open/edit/save and automatic reload after an external atomic replacement. Hosted Cocoa and wider native watcher coverage remain open |
| Native services | Manifest includes node-pty, @parcel/watcher, @vscode/sqlite3, native-keymap and other native packages | Root production graph is now pinned and installed without lifecycle scripts on macOS ARM64; 27 packages have native/WASM evidence. Other install roots remain unaudited. No Node addon loader/N-API. Establish each required package/ABI; implement engine-independent bindings or compatible service adapters as required. A Node/V8 host is not an allowed shortcut |
| Native child composition | Optional integrated browser imports WebContentsView and webContents; main workbench uses BrowserWindow | [Native child-view composition](../api/web-contents-view.md) passes shared offscreen Firefly/Electron and the complete hidden production Cocoa fixture, including stable page/process/channel identity, reparenting, viewport/ownership/registry and binary IPC cleanup. The real local desktop/NLS entry now passes these imports and passes the protocol service and, with the explicit native policy adapter, passes local IPC and permission registration and reaches webRequest.onBeforeRequest with optional capture explicitly disabled. Actual integrated BrowserView session/subframe/CDP requirements remain unsupported; on-screen/GPU/AX/performance and native Linux/XCB/Windows acceptance remain unverified |
| OS-backed secret storage | Actual EncryptionMainService uses Buffer JSON plus synchronous encrypt/decrypt | [safeStorage](../api/safe-storage.md) passes native/public isolated macOS keychain tests and the unchanged compiled service write/read across two OS processes with 39 checked dependencies. Real Electron reference covers pre-ready behavior only. App-profile OS-held AES-256-GCM keys and Firefly ciphertext; Electron migration, async API and Linux/Windows providers remain unavailable. Component readiness is not production/workbench acceptance |
| Auxiliary/extension processes | Bootstrap names extension-host, shared-process, pty-host and agent-host roles | The [real LibJS utility fork/parentPort payload slice](../api/utility-process.md) has six native boundary tests; local public Firefly/Electron lifecycle, binary messaging and parent-teardown acceptance now passes. This does not accept actual Code-OSS utility execution. Native main-to-utility transferred ports now have duplex/lifetime acceptance. Authentication forwarding, engine flags except the exact --expose-gc opt-in, arbitrary child transfer lists and unsigned-library loading remain unsupported. Then accept extension-host runtime, shutdown/crash recovery and declared extension limits; spawning an executable alone is insufficient |
| Renderer and webviews | Complete workbench and extension UI require actual browser behavior | Monaco proof is only a subset. Run the real workbench; verify DOM/CSS/input/clipboard/workers/webviews, then required WebAssembly/storage/security features. Unmeasured features remain unverified |
| Platforms/distribution | A usable desktop app requires the native host and packaged helpers | Windows desktop/sandbox/package and complete Linux packages remain open. Keep macOS/Linux/Windows acceptance separate |

Primary source evidence at the pinned commit:
[bootstrap](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/src/main.ts),
[compile cache](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/src/vs/base/node/nodeCompileCache.ts),
[main implementation](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/src/mainImpl.ts),
[preload](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/src/vs/base/parts/sandbox/electron-browser/preload.ts),
[port acquisition](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/src/vs/base/parts/ipc/electron-browser/ipc.mp.ts),
[binary port protocol](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/src/vs/base/parts/ipc/common/ipc.mp.ts),
[file provider client](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/src/vs/platform/files/common/diskFileSystemProviderClient.ts),
[file provider server](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/src/vs/platform/files/node/diskFileSystemProviderServer.ts),
and [dependency manifest](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/package.json).

A prior targeted local non-GUI probe with the then-existing standalone Mite executable
reports explicit missing built-ins for node:module/node:v8/node:perf_hooks and a
missing original-fs package. That confirms those import blockers, not a launch of
Code-OSS or a current-master full runtime validation.

The new [node:module utility slice](../api/module.md) implements createRequire over
the existing native loader, with shared CJS/JSON instances, real package require
conditions and actual GC acceptance locally on macOS. This targets the pinned
[bootstrap-node createRequire call](https://github.com/microsoft/vscode/blob/6531648f5ace8b77ae799262bdc97bf048461938/src/bootstrap-node.ts#L7).
The later genuine Module interception and controlled CJS workflow are accepted
above. Compile-cache imports and node:v8 remain separate unsupported APIs; the
explicit application cache adaptation below handles those optional engine imports
without claiming them in Mite's public inventory.

The newer non-GUI **mite-code-oss-bootstrap** gate executes the actual pinned
bootstrap-node.ts after type erasure, using VSCODE_DEV=1. It proves module
evaluation, its SIGPIPE registration, original cwd capture and portable-mode
existing/missing directory/temp configuration locally on macOS. It leaves all
source algorithms intact. It does not call the exported developer loader-hook or
global-search customization, and does not activate packaged ASAR support. Those
paths, transitive mainImpl and desktop launch remain open. Node is
only the development oracle/type stripper; Mite still executes with LibJS alone.

The [performance clock slice](../api/perf-hooks.md) supplies native global/module
now/timeOrigin. Its gate runs the actual pinned common/performance.ts after
development-only type erasure in both Node and Mite: origin-backed startup marks,
explicit timestamps and clearing pass using Code-OSS's own fallback. The unmodified
source/hash manifest and MIT license live in vendor/code-oss-tests. This is one
real upstream module, not mainImpl or the desktop bootstrap. Full performance
timeline/profiling APIs remain open.

The [original-fs slice](../api/original-fs.md) passes real raw file IO, descriptor
interoperability and public-fs patch isolation in the native macOS Firefly starter
and Electron console reference. It registers only in the trusted main process;
standalone Mite keeps ordinary npm resolution. This removes that import dependency
for unpacked trees, not ASAR support or the remaining Code-OSS startup blockers.

The first [internal binary snapshot/wire slice](../architecture/0099-bounded-native-binary-wire.md)
passes local macOS native/separate-process tests. It now preserves typed-array/
DataView offsets, repeated-view identity and shared backing with raw attachments.
Later native document-channel and public binary gates now prove bounded Buffer/Uint8Array
invoke/reply/send locally on macOS. MessagePorts, larger-file streaming and fresh
Linux/Windows execution remain required.

The [native byte channel](../architecture/0100-native-byte-channel.md) also passes
its local macOS component/owned-child gate. This supplies a real byte transport,
not yet a document-bound Code-OSS or public Firefly IPC path.

The next [trusted endpoint handoff](../architecture/0101-trusted-byte-endpoint-handoff.md)
adds a real headless WebContent integration gate: native handle delivery, PID/cookie
correlation, raw byte echo and default/invalid/duplicate denial controls. The later document-bound handoff and raw application channel now install the actual
product helper receiver with epoch/document/PID validation and revocation. Public
binary/event IPC has local acceptance; port handoff remains required for Code-OSS.

## Bootstrap implementation checkpoints

These checkpoints predate the integrated workbench acceptance at the top of
this page.

An [audited source overlay](../architecture/0105-code-oss-native-identity.md) now
handles the first native identity checks without fabricating Node metadata.
This preserves actual native environment/cwd instead of Code-OSS's web fallback;
it does not supply desktop identity/API behavior. The separate
[LibJS cache policy](../architecture/0106-code-oss-libjs-cache-policy.md) now removes
the optional cache's static import barrier. Actual full-source main.ts records
cache initialization and reaches mainImpl under a nonzero standalone-Mite probe.
The real Firefly host now supplies raw FS and an explicit import strategy through
[--electron-compat](../api/firefly-cli.md). With the actual [root production dependencies](../guides/code-oss-adaptation.md#prepare-actual-root-production-dependencies),
its diagnostic passes the registerHooks import and advances past util.promisify to unsupported Chromium enable-features without the engine overlay, or unsupported protocol privilege allowServiceWorkers with explicit --libjs-engine (exit 1).
The [resolve-hook API](../api/module.md#registerhooksoptions) has real generic tests;
Code-OSS’ Electron-only ASAR path remains untested/unimplemented. The [promisify API](../api/util.md) is now implemented and tested with real callback services.
The simple custom-protocol CORS subset now has actual native and public-renderer
acceptance; the prepared real entry passes corsEnabled and fails at allowServiceWorkers.
Implement required worker/handler behavior next, then follow each real startup failure.
Broader exports/options, workbench startup and other dependency roots remain unimplemented. No fake Electron objects or mainImpl replacements are used.

Choose general compatibility work against this application path first. Keep
security and the full native platform specification; deprioritize unrelated
Electron example breadth and new HTTP protocols.

The next internal [file-body component](../../firefly/native/protocol/files/README.md)
now passes real local macOS checked-file reads and 4 MiB streaming to a separate
native child, including HEAD/cancellation and file mutation errors. Versioned
response metadata now carries validated MIME/length and ordered HTTP headers to
the native consumer before the body. Native request ownership now adds bounded
jobs, expiry/cancellation and epoch/ID/offset frames, with real separate-child and
concurrent-budget tests. Renderer request admission/binding, response application
and general handler dispatch remain partial; this
does not yet load Code-OSS resources or resolve its protocol import.

The [LibWeb response adapter](../architecture/0116-libweb-protocol-responses.md)
now passes a local non-GUI real-file-to-ReadableStream gate with bounded credit,
GC and actual FetchController/reader cancellation. The
[native scheme-fetch seam](../architecture/0117-native-scheme-fetch-dispatch.md)
now passes actual JavaScript fetch/arrayBuffer, HEAD and AbortController over
real files in a same-process native fixture. Live helper/document binding and
the later public default-session file callbacks now cover a subset; broader handler/session APIs remain open.
This does not yet load workbench resources or establish general fetch compatibility.

The [native resource service](../architecture/0118-native-resource-request-service.md)
now transfers URL requests, consumer credit, cancellation and real file responses
across actual native parent/child processes, with local macOS acceptance. The main
side alone selects authorized paths. The next
[document-bound client](../architecture/0119-document-fetch-channel-client.md)
connects it to the real LibWeb response owner and global JavaScript fetch in a
separate native child, with local macOS acceptance. Exact document identity,
parallel quotas, real abort/reader cancellation and silent-peer expiry are checked.
The internal live helper/document routing is covered below; the public
broader protocol/session contract remains open. Code-OSS resources still do not load through
the product.

Inspection of the real navigation path identifies another prerequisite for the
first workbench URL: the [shared fetch classifier](../architecture/0120-custom-fetch-scheme-classification.md)
now routes registered standard schemes internally in engine/native UI checks.
The next [one-shot navigation scope](../architecture/0121-native-navigation-population.md)
now passes actual upstream population through the native resource channel, with
returned body/origin/CSP and refusal/cancellation checks. Navigation is still refused
without its explicit native handler and intent. Initial descriptor buffering is
limited to 16 MiB. The [native live helper path](../architecture/0122-live-helper-resource-navigation.md)
now loads and activates a real app-origin DOM through the production helper in a
local headless probe, with exact endpoint/navigation admission and absent page
privileges. The [exact-document handoff](../architecture/0123-live-document-resource-handoff.md)
now also loads external ESM, CSS and binary GET/HEAD in the real helper; wrong-ID,
missing/duplicate grants and revocation on navigation pass locally. The normal main
bridge now exposes [default-session public file callbacks](../api/protocol.md) and
automatic native grants, accepted with actual app HTML/ESM/CSS/binary loading locally.
Modern Response handlers and genuine file interception now also pass the public
round-trip gate. Broader session support and actual workbench startup remain open.

The pinned ProtocolMainService uses defaultSession.protocol.registerFileProtocol for
its authorized workbench files. The [native async authorization service](../architecture/0125-asynchronous-file-authorization.md)
now accepts delayed/out-of-order completions with quota/deadline/cancel ownership;
actual helper ESM/CSS/file loading passes with deferred native authorization. Default-session Main-VM
callback delivery and automatic grants now pass actual public-window tests. Modern
Response/file handlers and the unchanged protocol consumer now pass too. Required
privileges, native policy integration and the remaining Code-OSS services stay open.

## Remaining workbench acceptance

- Exercise shell and problem-matcher tasks, language servers, Git integration
  and additional extensions through the original public APIs. Repeat the
  workspace process task in native archives and on other platforms.
- Expand coverage for physical input, webviews and their worker resource path.
  Keep optional display capture and unsupported remote services visible in the
  [adaptation inventory](../guides/code-oss-adaptation.md).
- Reproduce the intermittent extension-host exit and verify its cause. Successful
  local runs establish the listed workflows for those runs.
- Repeat the macOS workflow in hosted release archives and establish native
  Linux and Windows packaged workbench acceptance independently.

HTTP/2/3, additional example breadth and visual website work remain behind this
path unless a real Code-OSS trace makes one of them necessary. The sequence below
retains the larger acceptance milestones; a successful import alone is insufficient.

1. **Reproducible bootstrap and transport slices:** preserve the pinned application
   baseline, executable/source versions and real failing startup trace. Implement
   binary IPC and the required event/port/preload contracts in separately tested
   native slices. Resolve first startup imports and distinguish legitimate
   engine-specific adaptation from missing general Node APIs.
2. **Actual workbench:** launch the pinned desktop application using Firefly, not a
   look-alike shell. Require native window, real workbench/Monaco editing, required
   resource protocols, configuration delivery and clean shutdown. Select the first
   working native platform without claiming the others are complete.
3. **Usable workspace:** open/edit/save files and folders, handle external file
   changes, search, settings and persistence. Implement efficient bounded
   [file and binary transport](../guides/file-transfer.md); test large files and
   sustained small edits rather than just a startup screenshot.
4. **Developer workflows:** real utility/extension host, a controlled extension/LSP
   corpus, integrated terminal/PTY, Git/tasks and webviews. Test required native
   dependency adapters, process failure and workspace-trust boundaries.
5. **Cross-platform acceptance and delivery:** run those same workflows in native
   macOS/Linux/Windows packages, including upgrade/relaunch/security/resource
   measurements. Expand extension compatibility with recorded exact versions.

Several subsystems are missing outright, so a credible date or completion
percentage needs a runnable pinned bootstrap and transitive API/package inventory.
A startup-only milestone must not be described as full VS Code support. Neither
HTTP/2 nor HTTP/3 is a prerequisite established by this initial audit.
