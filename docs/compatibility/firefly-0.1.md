# Firefly 0.1 development compatibility

Historical internal-boundary notes below retain the status at their implementation
time; the table and current API reference describe public availability.

The first Mite-driven native macOS ARM64 Firefly slice is implemented. Shared
Electron 45.2.3 migration fixtures pass in both runtimes with the module name
selected at import time. This does not establish general Electron compatibility.
Broader preload/contextBridge/IPC compatibility, Windows desktop and complete
Linux distribution remain outstanding. [Current support](../status.md) records
exact native source/run scope, example results and unaccepted new integrations.

The experimental [Linux renderer/helper path](../development/linux-renderer.md)
passes its native renderer/helper/window and relocated public application gates
at `19ad113` ([run 42316853517](https://github.com/jogibear9988/elytra/actions/runs/42316853517)).
This scoped Ubuntu 24.04 x64 Xvfb/Openbox acceptance includes HTTP/LibWeb,
preload/IPC, window sizing/centering, clipboard text and live sandbox activation;
it does not establish complete containment, screen/theme services or packaging.

| Surface | Status | Evidence / remaining acceptance gate |
| --- | --- | --- |
| Utility native GC flag | partial, local macOS | utilityProcess.fork accepts omitted/empty execArgv or exactly ['--expose-gc']; independent native allowlist, real child GC call/default absence, actual execArgv/appargs and cleanup pass. Other/duplicate flags fail before fork; fresh platforms and new Electron comparison remain unverified. [Contract](../api/utility-process.md) |
| Session webRequest | partial document/main/dedicated-worker transport | Local macOS offscreen tests prove cancellation before real HTTP/custom-provider dispatch, header replacement before CORS, canonical frame/ID metadata and main net interception; hidden Electron 45.2.3 shared cases pass. Six additional macOS offscreen groups cover native creator-bound dedicated Blob/module workers, HTTP/custom denial, asynchronous header edits, nested workers and stale decisions after parent/worker termination or navigation. Unbound/shared/service/worklet scopes, other stages, utility forwarding, distributed policy barriers and fresh platforms remain open. [Contract](../api/web-request.md) |
| Dedicated-worker protocol fetch | partial, local macOS offscreen | Real same-origin custom GET/HEAD module resources stream through the canonical creator document's native channel with copied packets, bounded credit and active scope revocation; nested worker and header/lifetime controls pass. Cross-origin custom, Range, worker builtin-file and broader worker/platform support remain unaccepted. [Contract](../api/protocol.md#dedicated-worker-resources) |
| original-fs | partial | Separate raw main-process FS/promises facade, physical bytes, cross-facade descriptors and patch isolation pass in the local macOS Firefly starter and Electron console reference. Host GC/standalone resolution checks also pass natively on Linux/Windows at 678c85e; Linux product execution pending, Windows desktop unavailable. ASAR virtual paths absent. [Contract](../api/original-fs.md) |
| `app`, lifecycle | partial | isReady/whenReady, ready, window-all-closed, before-quit, will-quit, quit, cancellation/retry and app.exit signed codes tested; nested quit is coalesced as an intentional difference; OS activation/dock/Cmd-Q and beforeunload remain incomplete |
| `BrowserWindow` | partial | Native macOS Qt/IOSurface view; scoped Linux X11 runtime geometry/app fixture passes at 19ad113; width/height/title/show/frame/x/y/useContentSize/backgroundColor/minWidth/minHeight/maxWidth/maxHeight, native outer/client bounds/size/position, AppKit centering, show/hide/focus, minimize/maximize/restore, registry, cancellable close and destroy; interactive constraint/frame/mixed-DPI parity, most options and beforeunload remain incomplete. [Geometry contract](../api/browser-window.md#outer-and-content-geometry) |
| Hidden title bar | partial, local macOS Cocoa acceptance | titleBarStyle:default/hidden; hidden preserves native AppKit controls, spans full content height, enables HTML drag regions and keeps native size constraints. Public cases match Electron 45.2.3; native recreation and an actual renderer/toolbar/button-hit batch pass. Custom traffic-light positions and reset pass the public Cocoa API and native geometry/hit-target checks. Cocoa titleBarOverlay:true exposes real navigator geometry and resize/move events. CSS environment variables, hiddenInset, fullscreen and Linux/Windows parity remain open. [Contract](../api/browser-window.md#hidden-native-title-bar) |
| First click on inactive windows | partial, local macOS Cocoa callbacks | BrowserWindow acceptFirstMouse defaults false and configures real per-content NSView callbacks; attached children inherit the current host policy. Hidden tests cover both settings, isolation, teardown and automatic native surface recreation. Real mouse activation and fresh platform execution remain open; explicit non-Cocoa requests reject. experimentalDarkMode is accepted only as a known inert legacy boolean. [Contract](../api/browser-window.md#first-click-on-inactive-windows) |
| Disabled native spelling | partial, local macOS offscreen | BrowserWindow and WebContentsView accept spellcheck:false only while the real native provider is absent; omission also disables spelling. Enabled spelling, languages, dictionaries and session controls remain unsupported. Hidden Firefly/Electron document loading and actual provider install/rejection/reset checks pass. [Contract](../api/browser-window.md#native-spelling-policy) |
| Opaque window/view backgrounds | partial, local macOS CPU acceptance | BrowserWindow constructor/getter/setter and WebContentsView setter reach native fallback and actual renderer canvas/clear. Public Firefly/Electron cases and seven offscreen native stages cover live changes, navigation, author CSS and independent child pixels. Transparency, physical CALayer/GPU and fresh Linux/Windows execution remain unverified. [Contract](../api/window-background.md) |
| Custom window chrome | partial | frame:false, top-document app-region/-webkit-app-region drag/no-drag CSS adapter; native drag/exclusion/double-click and actual LibWeb style/layout tests pass. Stylesheet/geometry/polling limits in ADR 0055; inline/shadow/frame/CSP/zoom/native resize parity remain incomplete |
| `webContents`, loadFile/loadURL | partial | Shared object, URL/title/PID access, did-finish-load and load promise; local files and an actual Mite HTTP server tested; file/connect errors and renderer-crash event tested; redirects, fragment navigation, overlapping loads and full error shapes need work |
| Renderer browser modules | partial | External local static/dynamic ESM, live bindings/cache, Unicode paths, navigation, MIME/CSP and absent native imports tested against actual Electron. HTTP modules have Designer evidence. [Scope and file policy](../guides/renderer-modules.md); workers/full module types remain unverified |
| App paths/default profile | partial | Real userData/sessionData selection before native initialization, actual settings/SQLite storage and cookie/localStorage persistence pass local macOS across two launches. Broader path names, storage APIs and fresh Linux execution remain required. [Contract](../api/app-paths.md) |
| app.enableSandbox | partial | Native early global requirement and actual sandbox:false override pass local macOS, with checked owned renderer Seatbelt state. Node-integration/context-isolation weakening remains unsupported; fresh Linux kernel acceptance required. [Contract](../api/app.md#appenablesandbox) |
| Renderer capability defaults | partial | No process/require/Buffer/Mite globals, node:fs import denied in shared HTML fixture; this is not a full sandbox/IPC security audit |
| `ipcMain`, `ipcRenderer` | partial | Native invoke/handle/handleOnce/removeHandler, early preload requests, mutable plain-data graphs, sender ownership, adversarial input, pending limits and navigation/closure tests pass; A new local macOS send-to-ipcMain event slice passes early/order/once/native sender/history/reload/credit/closure tests; The new main-to-preload send/listener subset also passes local macOS bind/clone/order/quota/reload/timeout retirement and fresh-document acceptance, with a real Electron positive reference. Bounded data callbacks now pass local native/public acceptance; private IPC module redaction now admits the supported event with an empty sender; individual raw methods remain blocked. A 64 KiB same-process contextBridge binary subset now passes local native/public tests; 64 KiB native process binary invoke/reply/send now passes local public/helper acceptance, with exact geometry, quotas and fresh-document routing. Main-to-preload DOM handoff and utility-to-renderer relay now pass a focused macOS offscreen fixture. Application IPC/contextBridge permit bounded 1 MiB binary graphs; utility/port messages retain 64 KiB. Fresh exact 1 MiB boundary execution and streaming remain open. Full callback publication, sync/port/subframe IPC and full clone types remain unsupported. [Contract](../api/ipc.md) |
| `MessageChannelMain` / `MessagePortMain` | partial | Main-realm ownership/copy/FIFO/transfer/GC and initial main-to-utility native transfer pass locally on macOS. Utility routes use bounded native pipe credits; failed admission preserves the old owner. Genuine isolated/principal DOM handoff and forwarding a utility-backed peer to a renderer pass the focused macOS offscreen fixture. Child-to-parent/nested native transfers, utility-to-utility forwarding, larger-file/zero-copy and fresh Linux/Windows remain unaccepted. MessagePortMain is not an exported constructor. [Contract](../api/message-channel-main.md) |
| `WebContentsView`, `BrowserWindow.contentView`, `webContents` registry | partial | Shared offscreen Firefly/Electron fixture passes real pages/PIDs/viewport, native child order/ownership/reparenting, detached navigation, explicit close/binary IPC and registry queries; seven Node/Mite policy groups and the full 88-suite non-GUI gate pass. The same complete hidden production Cocoa fixture passes; on-screen/GPU/AX/performance and native Linux/XCB/Windows acceptance remain unverified. No BaseWindow/View export, adoption, nesting, custom sessions/subframe preloads, radius/transparency styling, popups/CDP or actual Code-OSS integrated browser acceptance. [Contract](../api/web-contents-view.md) |
| `safeStorage` | partial, macOS | Genuine app-profile OS Keychain key and AES-256-GCM pass native/public isolated-keychain gates and actual compiled Code-OSS encryption-service persistence. Real Firefly/Electron pre-ready reference passes; post-ready Electron crypto is unverified. No Login-keychain test mutations, plaintext fallback, Electron ciphertext migration, async encryption or Linux/Windows provider. [Contract](../api/safe-storage.md) |
| `globalShortcut` | partial, macOS | Native exclusive Carbon registrations with selected-layout mapping, bounded callback ownership and cleanup. Controlled policy/Host/provider and original Code-OSS consumer gates are separate from physical key delivery and workbench acceptance; Linux/Windows providers are unavailable. [Contract](../api/global-shortcut.md) |
| `net` | partial | Native macOS passive availability and bounded system-proxy discovery; real HTTP/verified TLS transport shared by main and owned utility roles. Owned loopback/Electron reference covers uploads, redirects, credential stripping, decoding, body/abort/pressure and public-mutation isolation. Stateless transport does not share browser session cookies/auth/cache; configured proxies and unavailable platforms fail explicitly. Physical transitions and complete session/proxy/platform support remain open. [Contract](../api/desktop-net.md) |
| `utilityProcess`, child `process.parentPort` | partial | Real same-executable Mite/LibJS child, args/env/cwd, stdio, immutable serviceName/exit attribution and binary payloads are implemented. Initial main-to-utility native port transfer passes a real no-window fixture with failed admission, queued/binary traffic, credit pressure and close/exit. Utility-to-renderer relay passes focused macOS offscreen acceptance. Reverse/nested transfers, authentication forwarding, inspector flags, unsigned-library loading and complete Code-OSS SharedProcess services remain unsupported or unaccepted. [Contract](../api/utility-process.md) |
| HTML file input | partial | Owned Qt chooser and bounded regular-file snapshots; hidden native-view/actual-helper FileList/File.text/basename/cancel/navigation acceptance locally on macOS. No path provenance/large-file or platform-sheet acceptance. [Contract](../api/file-input.md) |
| Main-process browser zoom | partial, per webContents | Constructor zoomFactor, factor/level methods and properties use the actual native view, shared with preload webFrame; native range 0.3..5. Same-origin/session propagation, persistent preferences, visual zoom limits and fresh platforms remain open. [Contract](../api/web-contents.md#browser-zoom) |
| `webFrame` | partial | Preload factor/level getters/setters use native browser zoom; actual viewport/DPR/reload/isolation and Electron common reference pass locally on macOS. View-scoped range 0.3..5; other frame services absent. [Contract](../api/web-frame.md) |
| sandbox preload `process`, `additionalArguments` | partial | Native renderer identity, bounded per-window argv/environment snapshots, document-local mutation and reload isolation; actual helper and Electron reference tested locally on macOS. No Node/V8 identity, process events or memory measurements. [Contract](../api/sandbox-process.md) |
| preload, `contextBridge` | partial | Bounded top-level CommonJS preloads and frozen data/function APIs; trusted own source getters snapshot at publication with native/public acceptance; other accessor boundaries remain strict; first-script, navigation, process replacement and failure controls pass. [Contract and differences](../api/context-bridge.md); fixed invoke actions can call main-process handlers |
| `Notification` | partial; OS delivery untested | macOS UserNotifications provider and owned generation/event routing are implemented. Node/Mite controlled policy passes options, snapshots, quotas, failed events and shutdown/reentry; actual bare-CLI read-only preflight returns false. No authorization, bundled-app scheduling, visible alert, click/action or native Electron comparison accepted. Show acknowledgement means request accepted, not banner visible. Icons/replies/other properties and Linux/Windows providers remain unavailable. [Contract](../api/notification.md) |
| `powerMonitor` | partial macOS queries/passive observations | Genuine native read-only idle/thermal/power/capability queries and passive observer start/stop pass locally; Node/Mite controlled policy passes validation, epochs, listener lifecycle and disposal/reentry. No physical suspend/resume/lock/unplug/thermal/shutdown transition accepted. Optional event capabilities are honest; unavailable data is not replaced with AC/nominal/100-percent defaults. Shutdown is passive and preventDefault explicitly fails; Linux/Windows providers unavailable. [Contract](../api/power-monitor.md) |
| `powerSaveBlocker` | partial macOS native assertion lifecycle | Genuine IOPM create/readback/aggregate/promote/demote/stop/shutdown passes locally; controlled Node/Mite policy, exact native Host and provider failure/ownership checks pass. Native Windows/Linux providers unavailable; physical sleep prevention remains unaccepted. [Contract](../api/power-save-blocker.md) |
| `app` GPU policy / Compositor events | partial | Native early CPU selection, fresh known/unknown status and actual Compositor PID/wait-status forwarding pass local controlled/public and owned-process gates. Device/backend telemetry, other process roles and physical GPU/platform acceptance remain open. [Contract](../api/gpu.md) |
| `dialog` | partial | Qt message boxes and native macOS file panels, strict options, real parent ownership and bounded teardown. Controlled factory/Host/provider tests are separate from native UI/workbench acceptance; other-platform file selection remains unsupported. [Contract](../api/dialog.md) |
| Tray | unsupported | Native services and observable Electron fixture behavior |
| Menu, MenuItem | partial | Native application menus/checkboxes/properties/callbacks pass local macOS Qt/LibJS and public-host gates. Popup, accelerators and broader roles remain unavailable; fresh Linux acceptance required. [Contract](../api/menu.md) |
| `screen` | partial | Native macOS display/work-area/scale/rotation/label/cursor snapshots pass a windowless OS probe; real API geometry/readiness/event policy passes in Node/Mite. Queued native notifications and the public Electron/Firefly macOS desktop fixture pass at 19ad113; physical hotplug/mixed-DPI acceptance pending. Linux X11 provider passes the independent native gate at 3936884; public query/error/notification wiring is implemented with its actual app gate pending; Windows display services remain absent. Conversions and further Display fields unsupported. [Contract](../api/screen.md) |
| `clipboard`, `ClipboardItem` | partial | Electron 45 async text/MIME-item API; private native macOS pasteboard probe and actual Node/Mite factory tests pass for text/HTML/RTF, UTF-16 conversion, snapshots, promises and failed preparation. Public macOS Electron/Firefly fixture passes at 19ad113; isolated X11 protocol peers and public Linux text integration also pass. Images/files/custom formats, multiple-item writes, broader interop/races, Wayland and Windows remain unfinished. [Contract](../api/clipboard.md) |
| `desktopCapturer` | partial metadata API; native enumeration untested | macOS ScreenCaptureKit metadata provider and asynchronous dispatcher are implemented; Node/Mite policy, controlled production-host worker dispatch and actual no-prompt permission/display preflight pass. No valid OS/Electron source enumeration, permission-dialog, screenshot or media-stream acceptance. Explicit zero thumbnail dimension required; icons/nonzero thumbnails and media binding are unsupported. Linux/Windows providers explicitly unavailable. [Contract](../api/desktop-capturer.md) |
| `nativeImage` | partial empty-image subset | Real createEmpty/empty NativeImage values pass Node/Mite policy and measured Electron45.2.3 empty-value comparison. Nonempty image factories/codecs, representations, filesystem thumbnails and native handles explicitly fail. No screenshot/image-pixel acceptance. [Contract](../api/native-image.md) |
| `shell` | partial macOS native integration | openExternal/openPath/showItemInFolder/trashItem use NSWorkspace/NSFileManager, with owned asynchronous delivery. Shared Node/Mite policy and exact native Host/provider controlled checks pass; genuine owned-file Trash/restore passes locally. Visible launch/activation/Finder selection and native Windows/Linux support remain unaccepted. Beep/shortcuts unsupported. [Contract](../api/shell.md) |
| `systemPreferences` | partial macOS scalar defaults/passive notifications/status | String/boolean defaults and local/distributed/workspace observers are implemented with bounded ownership; genuine read-only OS queries and isolated-suite write/readback/local delivery pass locally. Screen preflight false reports unknown; no real permission request/capture or physical system-event acceptance. Native Windows/Linux unavailable; other types/permissions/posting/appearance/EventEmitter APIs unsupported. [Contract](../api/system-preferences.md) |
| `webFrameMain`, `webContents.mainFrame`, IPC senderFrame | partial read-only identity | Actual canonical main/same/cross-origin metadata, internal/OS process identities, ancestry, lookup, same-document retention, new-document/close retirement and genuine IPC aliases pass locally on macOS; shared Electron 45.2.3 cases pass. Available before application IPC; no fabricated payload-URL frames. Routing methods/events, complete Chromium/BFCache lifecycle and fresh Linux/Windows execution remain open. [Contract](../api/web-frame-main.md) |
| `session` | partial | Default contents expose the default session/protocol singleton. Named non-persistent partitions share site data and OPFS by name and isolate it across names on macOS. Document-bound check/request handlers pass local macOS native and renderer query/denial, frame ownership, replacement/reset and stale callback gates; twelve native identity/grant/revocation cases pass without device access. Default/reset denial and replacement revocation are stricter than Electron. Media grants, display capture, worker permission policy, persistent partitions, named session handlers and full native platform/device acceptance remain open. [Contract](../api/session.md) |
| app locale/languages | partial | Native preferred languages/country before readiness, regional locale and selected engine language afterward; actual macOS Foundation/public-host acceptance passes without windows. Qt Linux fallback/name differences and fresh hosted execution remain open; no Windows provider or Chromium locale-pack parity. [Contract](../api/app-locale.md) |
| app.commandLine | partial | Actual launch-switch observation, before-ready native lang and startup-only compositor CPU painting pass local macOS, including shared Electron read observations. Chromium/Blink/V8 switches remain unsupported. [Contract](../api/command-line.md) |
| contentTracing | partial | Real native main event durations, bounded filters/buffers and async trace-event JSON output/retry pass local macOS. Renderer/helper/sampling/heap/Perfetto protobuf support remain unfinished; fresh Linux acceptance required. [Contract](../api/content-tracing.md) |
| `crashReporter` | partial | Real local main/owned-helper native crash capture and next-launch recovery pass on macOS, with frozen annotations and configured crashDumps. Uploads, dynamic extras, report lists and Windows capture remain unsupported. [Contract](../api/crash-reporter.md) |
| `protocol` | partial | registerSchemesAsPrivileged publishes the immutable native standard/secure origin table before readiness/helper launch. Atomic refusals and real main ESM/CommonJS exports pass locally on macOS. Default-session registerFileProtocol/unregisterProtocol/isProtocolHandled and actual custom-window ESM/CSS/file loading now pass locally, including asynchronous callbacks and revocation. Simple cross-origin GET/HEAD between owned custom-origin documents and opted-in file schemes now has native CORS validation, response filtering and target revocation. Modern handle/unhandle and main net.fetch dispatch now stream genuine Response bodies/status/headers; native file interception, removal/reactivation, CSP, cancellation and closed-owner tests pass offscreen locally. HTTP(S) interception, credentialed/preflight/worker/frame CORS, partitions and other privileges remain unsupported. [Contract](../api/protocol.md) |
| `nativeTheme` | partial | Actual macOS dark/accessibility snapshots, application source selection and queued updates; native notification teardown and Node/Mite policy pass. Targeted Firefly/Electron CSS queries pass for existing/new hidden windows. Physical changes, visible native chrome, hidden media-event timing and Windows/Linux need acceptance. [Contract](../api/native-theme.md) |
| Chromium/V8 APIs, Chrome extensions | unsupported | Outside the initial scope |
| Packaging on Windows/macOS/Linux | partial | Experimental macOS ARM64 bundles and published Alpha 2; later optimized artifact. Ubuntu 24.04 x64 X11 stripped archive/ELF provenance and extracted bundled Designer edit/Monaco/HTML controls pass at 197cd2a ([run](https://github.com/jogibear9988/elytra/actions/runs/42379262065)); Actions candidate uploaded. Windows packages, broader Linux distribution, Developer-ID/notarization, installers and older-macOS validation remain outstanding |

Use `require('firefly')` or ESM imports from `firefly` in the main process. The
explicit [--electron-compat option](../api/firefly-cli.md) aliases the actual
main/preload subsets; default resolution and unsupported exports stay unchanged.
Standalone Mite does not register or depend on Firefly.
Only width, height, x/y, useContentSize, title, show, frame, absolute CommonJS preload, bounded additionalArguments and the secure
default webPreferences settings are accepted. Unknown options, nodeIntegration=true,
contextIsolation=false fails explicitly. sandbox=false fails unless early global
app.enableSandbox overrides it while preserving native sandboxing. Dimensions are restricted
to integer values in 1..16384. Extra load options are not implemented. The
contextIsolation setting requires the implemented isolated preload world; it cannot
be disabled. Native ES module preloads remain unsupported; bundle authored ESM
into the supported payload. IPC currently supports request/reply only.

Named ESM exports are fixed snapshots of app, BrowserWindow and ipcMain; CJS and ESM share
the same objects. Relative loadFile paths use the application entry directory.
No BrowserWindow creation is allowed before app is ready. The GUI driver currently
polls Mite's nonblocking libuv pump every millisecond; idle-efficient backend
notifier integration is still required. Main callbacks enter the Mite checkpoint
boundary, and reentrant GUI pumps are deferred.

The completed macOS ARM64 package gate at 8dc5830
([run 42348529659](https://github.com/jogibear9988/elytra/actions/runs/42348529659))
passes native desktop/reference tests, all six shared example smoke slices and
the packaged Designer's edit/Monaco/HTML window-control checks. Earlier local
desktop-lock failures remain historical observations in PROGRESS.md; they do not
describe this completed hosted run. This is scoped macOS evidence, not Windows
desktop or complete Linux package acceptance.

app.exit(code) accepts signed 32-bit integers, bypasses quit/close cancellation and
emits closed before quit with the requested code. The explicit code takes
precedence over process.exitCode. Like the tested Electron binary, it returns to
the current JS call; later async callback timing is not claimed compatible.
Nested app.quit calls within a running quit attempt are coalesced, preventing
recursive duplicate events. Electron 45.2.3 repeats before-quit/close in the bounded
reference fixture; this difference is deliberate and tested separately (ADR 0025).

## Historical implementation stages

The following notes preserve the sequence of internal bridge development. Statements
that public preload/contextBridge/IPC are unavailable describe those earlier stages;
the current partial public contracts are in the table above and the
[API reference](../api/index.md). Do not use these historical stages as the current
support inventory.

An internal synchronous isolated-world adapter now passes native LibWeb tests for
separate globals/intrinsics/wrapper expandos, shared DOM and GC/detach lifetime.
A separate macOS prototype helper also proves before-first-script ordering in
top-level/srcdoc documents and cleanup through 70 frame cycles, with the original
helper as a negative control. It runs a harmless compiled marker, not user preload,
and is not selected by the public app. Async revocation, contextBridge and IPC
remain unimplemented; those public APIs remain unsupported (ADRs 0026, 0027).

The internal helper now also verifies frozen, data-only cross-world snapshots
before first author scripts. Native tests cover cycles, sparse arrays, aliases,
GC, prototype safety, trap-free rejection and snapshot size limits (ADR 0028).
This does not enable the public bridge: function/Promise forwarding, document
revocation, IPC validation and hard enumeration scratch-memory bounds remain open.

Internal synchronous function endpoints now round-trip copied data with fixed
error sanitation, native reentry rejection and explicit/document-inactivity
revocation. SDK and actual helper tests cover retained functions after frame
removal, including 70 cycles (ADR 0029). Public preload/contextBridge/IPC remain
unsupported: async Promise/callback lifetime and validated transport are still open.

Internal function results may now forward actual source Promises to separate
target Promises with copied fulfillment and fixed rejection errors. Initial
implementation froze fulfillment; the current result-copy correction makes it
mutable to match Electron while retaining frozen initial API publication. SDK and
actual helper gates cover pending limits, frame-removal rejection and ignored late
results (ADR 0030). This revokes forwarding only; source job cancellation, callback
arguments and transport validation remain open. Public APIs remain unsupported.

The internal helper now also blocks registered-world Promise jobs after detach or
document removal, including tested await/async-generator and bound/proxy paths.
SDK controls and actual helper PID/DOM checks pass (ADR 0031). Timers, WebIDL/DOM
callbacks, queueMicrotask and other async boundaries remain open; public
preload/contextBridge/IPC remain unsupported.

Guarded Promise jobs now retain native ownership through in-flight detach/last
external release. SDK and actual helper reaction/await/generator tests pass,
including self-removing frames and independent target Promise settlement (ADR 0032).
This does not establish timer/DOM/WebIDL callback safety or enable public preload.

Source Promise reasons/Promises are now excluded from principal page rejection
events, with a reproduced pre-filter leak and passing SDK/helper controls (ADR 0033).
Foreign Promise constructors and later handling are covered without invoking source
reason getters. This is an internal boundary fix; public preload remains rejected
and other callback/error routes still require work.

An owned compile adapter now gates non-Promise Report-style WebIDL callbacks.
queueMicrotask ordering, cancellation, in-flight owner lifetime and error isolation
pass SDK/helper tests; ordinary renderer and Firefly/Electron regression gates
also pass (ADR 0034). Other callback conversions and timer/listener resource cleanup
remain incomplete. No public preload/contextBridge/IPC support is implied.

Internal source timeouts/intervals now release their specific native timer/map
entries at physical world detach. SDK native-state/GC tests and a helper test with
a continuing page interval pass (ADR 0035). This is not public preload/timer parity;
string-handler realm policy and other native resources remain incomplete.

Internal MutationObserver delivery now reconstructs record arrays and native DOM
wrappers in the source world, preventing page prototype influence. Specific native
registrations/records are disconnected at physical detach; SDK and actual helper
page-observer controls pass (ADR 0036). Other observers/listeners and callback
conversions remain incomplete; public preload/contextBridge/IPC stay unsupported.

Internal function/object event listener dispatch now checks source lifetime before
native Event/receiver wrapping. Getter/proxy/last-owner detach and source error
privacy have SDK/helper coverage (ADR 0037). Page listeners keep working. Listener
registration removal, handler attributes and script-valued event fields remain
open; this does not enable public preload or a general callback membrane.

Internal source listener registrations and exact signal abort algorithms now release
at physical world detach, including duplicate registration and callbacks registering
after logical detach. Native-state/GC and helper page-listener/signal controls pass
(ADR 0038). Handler attributes, other observers and script-valued event fields remain
open; public preload/contextBridge/IPC remain unsupported.

Internal native on… handler dispatch now checks source lifetime before wrapping,
redacts errors and converts beforeunload results within the retained source frame.
SDK/helper and app regressions pass (ADR 0039). Shared handler maps/raw callback
getters and handler cleanup remain unresolved; direct calls can bypass native
dispatch. Public preload/contextBridge/IPC stay unsupported.

Registered internal worlds now have private native on… handler maps. Their getters
return their own callback/null; page and other-world handlers keep separate identity
and delivery. SDK/helper GC, ordering, inline attribute, erasure/rearm, foreign-
callback and independent detach controls pass (ADR 0040). Other event fields,
observers and callback boundaries remain incomplete; public preload/contextBridge/
IPC remain unsupported.

Internal CustomEvent.detail now keeps same-world identity and uses bounded frozen
snapshots across registered world boundaries, with stable per-event/reader cache
identity. This is an **intentional difference** from raw cross-world mutation
sharing. SDK/helper provenance/trap/GC/reset/revocation controls and app regressions
pass (ADR 0041). Original native payload retention, other event fields and the full
membrane remain incomplete; public preload/contextBridge/IPC stay unsupported.

Internal ErrorEvent.error and window.onerror's fifth argument now share the bounded
frozen snapshot policy across registered worlds (ADR 0042). Same-world identity,
getter/argument cache identity and ordinary native page errors have SDK/helper
coverage. Cross-world Error instances and other non-data values remain unsupported;
rejected owned handler arguments are redacted before invocation. Generic reader
errors have no Source stack frames. Public preload/contextBridge/IPC stay rejected.

Internal MessageEvent.data now uses the same bounded frozen snapshot policy for
registered cross-world reads (ADR 0043). Same-world identity and native page message
deserialization remain unchanged. SDK/helper native postMessage, init/cache/GC and
source detach controls pass. Non-data clone types, real transferred ports and sender
authentication remain incomplete; this does not enable public preload or IPC.

Internal principal listener/handler/report-style callback and event error reporting
entries now hide ambient Source contexts and preserve page Promise/timer ownership
(ADR 0044). SDK/helper stack, job, timer, foreign beforeunload conversion and
last-owner/GC reentry controls pass. Other WebIDL modes, arbitrary native callbacks/
transfers and shared registries remain incomplete. Public preload/contextBridge/IPC
remain unsupported.

Internal NodeIterator/TreeWalker native filter invocation now checks Source lifetime
before wrapping/lookup and retains owners through numeric return conversion
(ADR 0045). Source callback/conversion exceptions intentionally become generic
caller-realm TypeErrors; ordinary page errors stay unchanged. SDK/helper conversion,
last-owner/GC, revocation and page-job controls pass. Cross-world .filter getter
access remains unsafe/unimplemented; public preload/contextBridge/IPC stay rejected.

Internal NodeIterator/TreeWalker .filter getters now preserve own-world identity and
reject cross-world callback references with reader-realm TypeErrors (ADR 0046).
Constructor provenance, nested guard handling and sticky revocation prevent raw
callback release after Source detach/writer GC; getter/proxy traps are not called.
SDK/helper native traversal, identity/null, callback-kind and GC controls pass.
Unknown provenance/unresolved callable realms reject explicitly. Native container
retention and other API boundaries remain incomplete; public preload/contextBridge/
IPC stay unsupported.

The native publication engine now composes nested data/function APIs atomically
(ADR 0067). It freezes copied data, preserves cycles/function aliases, rejects
occupied names and unsupported/trapping values without partial publication, and
revokes exported functions/pending promises on source detach. SDK and actual
sandboxed helper tests cover principal reentry and removed-frame lifecycle. This
is an internal integration step: public preload selection, production helper
staging, navigation policy and main/renderer IPC still need implementation.

Public CommonJS preload selection and a separate production renderer helper now
compose those boundaries (ADR 0068). Application and packaged tests cover native
window identity, first-script installation, navigation/process replacement, restricted
require and fail-closed evaluation. IPC and general callback/DOM parity remain open.
