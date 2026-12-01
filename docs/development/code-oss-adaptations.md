# Code-OSS adaptation and removal tracker

This is the inventory of the current pinned Code-OSS development overlay and its
seven optional package adapters. Temporary application changes are permitted while
the genuine Mite/Firefly capability is developed, provided the reason, replacement
and removal check remain recorded here. An adapted application reaching a later
startup phase does not establish compatibility with unchanged Code-OSS.

The source pin is recorded in `vendor/code-oss-tests/manifest.json`. The overlay
entry point is `tooling/code_oss/overlay.py`; package selection is in
`tooling/code_oss/compile.mjs`. Owned TypeScript helpers live in
`firefly/compat/code-oss/`. This tracker supplements the
[adaptation guide](../guides/code-oss-adaptation.md),
[current compatibility blockers](../compatibility/vscode.md) and
[validation history](../PROGRESS.md). Those records retain the evidence for each
implemented slice; this document does not promote source-policy checks to desktop
acceptance.

## Rules and status

Each active `CA-*` adaptation below has an **open removal TODO**. CA-18 records
the first source-workaround removal; its original-consumer acceptance is still open. “Port” means a genuine alternate
implementation is selected, but the application/package source still differs.
“Deferral” means functionality is unavailable or behavior is intentionally reduced.
“Build” means source compilation, resources or diagnostics, rather than an API
implementation. None is permission to accept unsupported public options silently.

The overlay preserves the original Node/Electron branches. Local deferrals require
the explicit verified Mite/LibJS local-desktop policy and publish unavailable-feature
status where described. Mite must not acquire invented Node/V8 versions to remove
these branches. Permission handlers, webRequest security filters, sandbox requests
and origin/document checks are not optional startup obstacles to strip away.

Removal requires restoring the pinned upstream bytes, removing the corresponding
helper/import and manifest entry, and running the original consumer against the
real replacement. Keep drift/refusal and ordinary Electron controls until that
removal is accepted. A provenance hash proves which bytes ran, not that their
semantics are correct. Do not close these TODOs merely because startup advances.

## Application behavior changes

Source names below are the pinned input aliases used by the overlay; their exact
upstream paths and hashes are in the vendor manifest and transformer constants.

| TODO / status | Current change and why | Genuine replacement and removal validation |
| --- | --- | --- |
| CA-01 — Port | `overlay.py`: `platform.ts` and `process.ts` recognize truthful `versions.mite` alongside `versions.node`. Upstream otherwise misclassifies native Mite execution. | Prefer upstream runtime-neutral native-process detection. Remove the overlay when unmodified platform/process consumers select the correct native OS, environment, locale and scheduling behavior without a fake Node identity. |
| CA-02 — Deferral | `nodeCompileCache.ts`, `compile-cache.ts`: replace Node/V8 compile-cache imports with explicitly disabled LibJS policy; generation, V8 statistics and unsupported readiness operations reject. `local-desktop.ts` omits the cache path. | Provide an actual compatible cache lifecycle backed by LibJS, or upstream an explicit engine-independent disabled-cache mode. Verify original enable/generate/readiness branches and real restart behavior; no fabricated cache files or statistics. |
| CA-03 — Deferral | `engine.py`, `mainImpl.ts`, `engine-policy.ts`: omit audited implicit Chromium/Blink engine-tuning switches on LibJS. Explicit unsupported user engine/debug/security requests still reject. | Implement only meaningful native equivalents, or upstream engine-specific configuration selection. Verify every original switch's intended effect or an explicit upstream alternate-engine branch before removing its omission. Chromium-only knobs cannot be “implemented” as inert Firefly options. |
| CA-04 — Deferral | `window_preferences.py`, `window-impl-main.ts`: omit only `v8CacheOptions: 'none'` under verified disabled-cache local mode. Cache-enabled or other requests reject. | Same real cache or upstream engine-selection work as CA-02. Restore the exact initializer; prove both cache branches and unchanged other webPreferences. |
| CA-05 — Deferral | `window_preferences.py`, `window-defaults-main.ts`: omit `enableDeprecatedPaste: true`. Deprecated synchronous script paste is not implemented; this does not establish native clipboard paste support. | Integrate genuine clipboard/paste routing with document permissions and activation. Restore the initializer and test actual editor paste, denied script access and native menu/keyboard paths. |
| CA-06 — Deferral | `window_preferences.py`, `window-preferences.ts`: skip optional TouchBar initialization; later TouchBar updates reject explicitly. | Implement native TouchBar objects, updates and ownership, or use an upstream supported opt-out. Restore construction and update sites; validate native controls and cleanup. |
| CA-07 — Diagnostic | `libJSFirstMousePreferences`: omit `acceptFirstMouse` only for the exact `firefly-view-offscreen` frontend, offscreen platform and explicit diagnostic flag. Production Cocoa still uses the actual per-view native first-mouse adapter. | Keep this separate from desktop acceptance. Remove when diagnostic fixtures no longer require the Cocoa-only option; validate the unmodified constructor on the selected frontend. No claim that offscreen input tests prove Cocoa behavior. |
| CA-08 — Deferral | `local_desktop.py`: browser/electron webview services reject creation; main webview service omits its protocol provider and rejects find/ignore-shortcuts operations. Webviews are disclosed disabled. | Implement real guest/embedded contents, protocol and origin isolation, IPC, preload and lifecycle semantics. Restore all three services together; validate real webview content, isolation, navigation and disposal. |
| CA-09 — Deferral | `local_desktop.py`: remote authority resolution, canonical remote URIs and actual remote-resource operations reject. The remote loader constructor skips channel registration. URI-provider factory construction is allowed; the returned callback rejects before producing an unsupported URI. `app.ts` omits the disabled remote channel/handler. | Implement real remote authority/channel/resource transport and authentication. Restore resolver, loader and main registrations; validate successful remote bytes plus denied/invalid authorities, cancellation and teardown. Do not move the rejection back to harmless factory creation. |
| CA-10 — Deferral | `local-desktop.ts`: reject remote CLI inputs and register only the audited `vscode-file` scheme privileges, without V8 code-cache privileges. Webview and remote schemes are excluded. | Complete CA-02/08/09 and each actual scheme privilege, then restore the entire original declaration. Verify routing, CORS, service-worker/cache behavior and remote CLI paths independently. |
| CA-11 — Deferral | `local_desktop.py`: omit only `setDisplayMediaRequestHandler` registration in `app.ts`; recording support reports false and recording/permission-settings attempts reject in `nativeRecordingService.ts`. Display capture is disclosed disabled. | Implement genuine display-source selection, OS authorization, capture and cancellation. Restore registration and recording methods; prove actual capture and denied/cancelled paths without weakening other permission handlers. |
| CA-12 — Deferral | `disabled_updater.py`: skip Darwin autoUpdater subscriptions only after upstream updater state is genuinely Disabled. Attempts to request updates remain unsupported. | Implement actual signed update lifecycle, or upstream a supported disabled-service branch. Restore subscription code and verify disabled startup plus explicit enabled update behavior. |
| CA-13 — Deferral | `utility_auth.py`, `utility-process-main.ts`: change the local opt-in `respondToAuthRequestsFromMainProcess: true` to false; disclose missing utility authentication forwarding. | Implement genuine parent/system-session authentication routing with bounded challenge/callback ownership. Restore the true option and validate challenge, cancellation, credentials handling and process exit. No fake authentication callback registration. |
| CA-14 — Deferral | Same utility helper opts out of `allowLoadingUnsignedLibraries: true`. It does not change entitlements or pretend NAPI addons can load. | Establish a real platform/native-library policy if needed, or upstream an explicit alternate-runtime choice. Restore the original option and validate actual library admission/refusal; do not relax code-signing security just to accept the option. |
| CA-15 — Deferral | `shared_process_debug.py`: omit only the pinned implicit development inspector default 5879 and its associated implicit flags. Explicit shared-process debug requests, including empty values, reject. Built/no-debug paths retain their original result. | Implement genuine inspector/debug functionality or use an upstream supported no-debug runtime profile. Restore original argv and test attachment/break/wait behavior; a truthful inactive `inspector.url()` is not a debugger backend. |
| CA-16 — Deferral | `agent_host_debug.py`: same restricted omission for implicit development agent-host inspector 5878. The agent process itself remains enabled. | Same debugger replacement as CA-15; restore original startup and verify the real agent still starts and can be debugged. |
| CA-17 — Deferral | `extension_host_flags.py`: retain the pinned IPv4-first DNS flag and omit the audited network-inspection and default inspector flags (development 5870 or built `--inspect-port=0`). Validated local tests retain the genuine native `--expose-gc` flag. | The signed macOS ARM64 Workbench on Ladybird `677f1ade2` verified the retained flag and effective IPv4-first DNS in both native extension hosts across a same-window folder switch. Restore the remaining flags only when inspector and network-inspection behavior is available, or upstream capability-specific startup. |
| CA-18 — Removed; original worker operations verified | Removed `diff_worker.py`, `diff-worker.ts` and their overlay registrations. The pinned `diffComputeService.ts` now keeps its original eager `worker_threads.Worker` import and constructor; no feature-disable status or forced diff error is inserted. | Genuine native worker threads now pass focused independent-VM, message, error, exit and termination checks. The original worker entry passes actual Mite count/detail/hunk calculations, forward/reverse edit reconstruction and joined termination (codeoss-original-diff-all-native.log). Actual Workbench service invocation remains unaccepted; source preservation alone never established it. |
| CA-31 — Deferral | `pty_host_debug.py`, `pty-host-debug.ts`: only the verified local Mite/LibJS desktop profile omits the pinned development parser default `port:5877, break:false`, disclosing unavailable `--nolazy`/`--inspect=5877` through immutable `_vscodeLibJSPtyHostDebugStatus`. Ordinary Node/Electron and built/no-debug preserve the original parser result; explicit debug flags, unexpected results/accessors and policy mismatches fail. | Implement a genuine inspector contract or use an upstream runtime-neutral disabled-inspector mode. Restore the pinned PTY-host starter and remove helper/import/manifest changes; verify explicit debugging, development defaults, built/no-debug, execArgv and actual terminal launch. Focused 32-case Node/Mite controls pass. Earlier actual attempts fail strict sh→Bash identity or time out. A later controlled diagnostic-flagged Code-OSS run passes real Bash PID/sendText/exit/physical bytes with15 processes stopped/cleanup0; a separate active-window transfer refusal leaves general reliability open. [ADR 0205](../architecture/0205-code-oss-pty-inspector-policy.md). |

CA-03's audited implicit tuning block includes the NetAdapter buffer feature,
DocumentPolicy crash stack configuration, GPU-channel establishment, compositor
memory and native occlusion tuning, CoreText font matching, browser zoom,
xdg-portal version, active WebGL context count and non-macOS global-shortcut portal
selection. The precise switch strings remain in `engine.py`; extending this list
requires a new audit, not a generic “ignore unknown switches” rule.

## Package source adapters

All seven are opt-in compiler flags. They retain ordinary Node/Electron package paths
and require the exact package/input hashes before selecting genuine Mite services.
These are application dependency ports, not a Node/NAPI compatibility layer. Their
existence still means this is an adapted application.

| TODO / status | Exact dependency / owned adapter | Why; replacement and removal validation |
| --- | --- | --- |
| CA-19 — Port | `@vscode/policy-watcher` 1.7.0; `tooling/code_oss/policy-watcher.mjs`; `--mite-policy-watcher` | Select `mite:policy-watcher` instead of the Node addon loader. It reads actual managed preferences and owns notifications; no fabricated empty policy snapshot. Replace with an upstream alternate-runtime loader or genuine compatible addon boundary. Restore the loader and run unchanged NativePolicyService/NativeManagedSettingsService, including actual reads, updates, removals and disposal. |
| CA-20 — Port | `native-keymap` 3.3.9; `native-keymap.mjs`; `--mite-native-keymap` | Select genuine Carbon keyboard layout/key mapping and change observation. Replace the addon dependency with upstream capability-based loading or a real compatible native boundary. Restore the package loader and validate actual layout/map/change events, platform failures and teardown. |
| CA-21 — Port | `@vscode/sqlite3` 5.1.12-vscode; `sqlite.mjs`; `--mite-sqlite` | Select `mite:sqlite`, backed by actual SQLite persistence, rather than NAPI. Replace through upstream alternate-runtime loading or a genuine compatible addon boundary. Restore the loader; run unchanged storage consumers against real database creation, transactions, readback and close/error paths. |
| CA-22 — Port | `@vscode/deviceid` 0.1.5; `deviceid.mjs`; `--mite-deviceid` | In `devdeviceid.js`, use real asynchronous uuid ESM import at an already asynchronous generation point because synchronous require(ESM) is unavailable. In `storage.js`, use real `node:fs` and recursive `mkdir` instead of fs-extra's eager dependency graph. IDs remain genuinely persisted. Replace with correct synchronous ESM loading and the needed filesystem contracts, or upstream async/runtime-neutral imports. Restore both files and prove stable identity across fresh processes and actual storage errors; never substitute temporary IDs. |
| CA-23 — Port / optional-feature deferrals | `undici` 7.29.1; `undici.mjs`; `--mite-undici` | Three audited files: `lib/core/util.js` leaves unavailable Node version metadata undefined rather than inventing a version; `lib/util/runtime-features.js` keeps a historical fallback for missing `node:worker_threads`. The current Mite builtin provides `markAsUncloneable`, and the pinned original feature probe detects it in the runtime fixture; `lib/web/webidl/index.js` makes only the absent ambient MessagePort trait false on Mite. All other required globals remain strict. The complete runtime JS audit establishes the version fields' unused status, not full Undici support. Replace with real worker/MessagePort facilities and upstream runtime-neutral feature/version detection. Restore each file separately and run original transport, WebIDL and clone tests. The feature-probe source restoration and packaged Workbench run remain open. |
| CA-24 — Port | `@vscode/fs-copyfile` 2.0.0; `fs-copyfile.mjs`; `--mite-fs-copyfile` | `native.js` selects real libuv file-copy/clone operations and native macOS volume clone capability; `cp.js` selects the actual bounded filesystem copier. No whole-directory native clone claim. Replace with upstream alternate-runtime loading or an actually compatible addon contract. Restore both files and verify file clone force/failure, directory copy, symlinks, errors and actual volume/platform capability. Other native platforms remain explicit until verified. |
| CA-30 — Port | `node-pty` 1.2.0-beta.18; `node-pty.mjs`; `--mite-pty` | Select real `mite:pty` only under Mite at the exact package entry; preserve original Node/Electron bytes, types and MIT license. The original addon/Node `tty.ReadStream`/fd-stream path is unavailable in Mite, so a genuine alternate backend is required. Restore the entry when an upstream alternate-runtime backend or a genuine compatible native-addon/TTY stream boundary exists. Verify unchanged spawn/ctty/session, byte flow, resize/signals, exit/reaping and actual Code-OSS terminal use. Native standalone/Firefly controls pass locally on macOS; after CA-31 a controlled diagnostic-flagged Code-OSS terminal workflow passes. Shared-credit reliability remains open. |

Package provenance records original/output/package/adapter hashes. Undici also
records the audited unchanged runtime files. `package-adaptations.mjs` verifies
retained adapters during additive refresh. `migrate-undici.mjs` is a narrowly
verified rollback/reapply tool for known earlier Undici records; it is not
permission to rewrite arbitrary stage metadata. These mechanisms must survive
until the corresponding source modifications are removed.

## Build, resources and diagnostic profile

These changes must also stay visible, but they are not replacements for missing
runtime behavior.

| TODO / status | Mechanism and reason | Exit or retention criterion |
| --- | --- | --- |
| CA-25 — Build | `compile.mjs` transpiles pinned actual TS/JS/JSON with the pinned build tool, preserves source imports/licenses and records input/output hashes. Prepared dependencies are verified; native install scripts are not silently treated as implemented addons. | Retain as reproducible build tooling, or replace with an upstream-supported Firefly build that preserves equivalent provenance. Verify original source inputs and actual runtime imports; successful compilation is not editor acceptance. |
| CA-26 — Build | `nls.mjs` extracts actual upstream NLS keys/English strings and emits the real catalog. `renderer-assets.mjs` stages actual CSS/fonts/resources and import-map/resource inputs. | Retain or use upstream-produced equivalent assets. Compare original keys/catalog/assets and load real workbench resources; no empty catalogs or placeholder styles. |
| CA-27 — Build adaptation | `css_development.py`, `css-development.ts`: replace development ripgrep CSS discovery with the compiler's actual staged CSS inventory. | Restore original discovery once its genuine executable/process/file contract is available, or use the supported built asset path. Verify the same real CSS entries, ordering, edits and missing-file failures. |
| CA-28 — Diagnostic profile | `probe-profile.mjs` consumes explicit `--native-title-bar`, creates a fresh owned private profile and extension directory, and writes supported `window.titleBarStyle: native` settings. It respects the option terminator and never overwrites personal settings/extensions. | Use only for diagnostics, including older previews that lack custom title-bar APIs. The scoped macOS `d9e818f874` run passed with the default title bar, and the extracted-release gate now selects that profile explicitly. |
| Package crash-reporter opt-out — removal pending | `tooling/build_code_oss.py` adds the application's own `--disable-crash-reporter` flag in the sealed sample entry. The default Code-OSS startup asks Firefly to suppress the OS crash handler, which Firefly explicitly refuses. | Implement and verify the native crash-handler policy used by the pinned application, or adopt an upstream capability-aware startup. Remove the sample flag and rerun both sealed launch gates with crash reporting enabled. |

The overlay is applied to a separate build tree; the pinned checkout and Ladybird
remain unmodified. Electron-to-Firefly host selection is explicit integration, not
an Electron version impersonation. Native framework fixes such as real IPC,
filesystem, crypto, contextBridge result copying and actual window behavior belong
in Mite/Firefly, not in expanding this overlay indefinitely.

## Tracked removal checklist

These checkboxes remain open even where a genuine native adapter is implemented.
Closing one requires the original-path validation specified in its inventory row.
Build/diagnostic items may instead be retained explicitly after review.

- [ ] CA-01: upstream truthful native-runtime detection.
- [ ] CA-02: replace disabled Node/V8 cache imports and cache-path omission.
- [ ] CA-03: replace each omitted implicit engine-tuning switch.
- [ ] CA-04: remove disabled `v8CacheOptions` omission.
- [ ] CA-05: replace script-paste omission with genuine paste semantics.
- [ ] CA-06: replace TouchBar initialization/update deferral.
- [ ] CA-07: retire or explicitly retain offscreen-only first-mouse diagnostic omission.
- [ ] CA-08: restore webview creation, protocol, find and shortcut integrations.
- [ ] CA-09: restore remote resolvers, URI callbacks, loader channel and main handlers.
- [ ] CA-10: restore remote CLI inputs and each omitted scheme privilege.
- [ ] CA-11: restore display-capture registration, recording and permission-settings paths.
- [ ] CA-12: restore updater integration or upstream its genuine disabled branch.
- [ ] CA-13: restore genuine utility authentication forwarding.
- [ ] CA-14: resolve unsigned-library policy without weakening native security.
- [ ] CA-15: remove implicit shared-process inspector deferral.
- [ ] CA-16: remove implicit agent-host inspector deferral.
- [x] CA-17-DNS: retain the original DNS-order flag and verify its effect in a native utility child and both packaged Workbench extension hosts across a folder switch.
- [ ] CA-17: restore the extension-host inspector and network-inspection paths and verify those paths in the packaged Workbench.
- [x] CA-18: remove the lazy diff-worker source helper/transform; keep the original eager import and constructor.
- [x] CA-18-V: run the unchanged diff-worker count/detail/hunk handlers and disposal against genuine workers.
- [ ] CA-18-I: accept actual Workbench diff-service invocation through its normal application lifecycle.
- [ ] CA-19: remove policy-watcher package loader modification.
- [ ] CA-20: remove native-keymap package loader modification.
- [ ] CA-21: remove sqlite package loader modification.
- [ ] CA-22: restore deviceid UUID loading and storage dependency paths.
- [ ] CA-23: restore Undici version, optional worker trait and MessagePort trait paths.
- [ ] CA-24: restore fs-copyfile native loader and cp paths.
- [ ] CA-30: restore node-pty entry after genuine upstream alternate backend/native boundary and original terminal acceptance.
- [ ] CA-31: restore the original PTY-host inspector parser call after genuine inspector/upstream disabled-debug policy and actual terminal acceptance.
- [ ] CA-25: review continued use of the owned compiler/dependency build path.
- [ ] CA-26: review continued use of owned NLS/resource staging against original assets.
- [ ] CA-27: restore CSS discovery or accept an upstream built-resource path.
- [ ] CA-28: validate default captions separately; retain native-titlebar profile only explicitly.

The open Workbench worker validation also includes the original browser module
worker path, separately from CA-18's Mite `worker_threads` checks. The November 17
`codeoss-websocket-start.log` reaches a real `blob:vscode-file:` worker but reports
that its fetched script is null. The original `webWorkerServiceImpl` creates an
`application/javascript` Blob containing an `await import(...)` bootstrap; no
Code-OSS worker omission or replacement is justified by this failure.

The owned transport composition wraps Fetch's response selection with
`WebRequestGate::before`, including Blob fetches. Code-OSS installs a session
`onBeforeRequest` listener. With that policy active, `Gate.cpp` rejects fetches
from another agent thread before upstream Blob loading runs. This is the concrete
owned scope limitation that produces the null script, not evidence of a missing
Blob or an invalid custom-scheme origin. Upstream Blob lookup, partition checks,
MIME validation and module parsing must remain authoritative.

[Electron 45.2.3's loader integration](https://github.com/electron/electron/blob/v45.2.3/shell/browser/electron_browser_client.cc)
uses a URL-loader proxy for webRequest. Its pinned
[Chromium 156 worker loader](https://github.com/chromium/chromium/blob/156.0.8078.80/content/browser/worker_host/worker_script_fetcher.cc)
selects an existing Blob loader directly for a Blob worker's main script, outside
the default network-factory construction. This supports reviewing Blob scheme
handling separately; it does not justify bypassing HTTP or custom-protocol
interception merely because the request comes from a worker.

The initial native replacement is now implemented as an authenticated worker
fetch scope ([ADR 0200](../architecture/0200-authenticated-worker-fetch.md)). It composes the SDK `PageClient::start_dedicated_worker` / `DedicatedWorkerThreadLink` lifecycle
and `WorkerHost::run` / its `perform_fetch` hook without modifying Ladybird.
`WorkerAgentStartRequest` supplies a native owner token, serialized outside
settings/environment ID and worker URL; the thread link supplies weak owner-loop
posting and termination. These are starting points, not a document capability:
the serialized document contains a URL rather than canonical document identity.
The implementation captures the actual creator's document/navigable, owning
view/session and generation at admission, retains an explicit parent chain and
revokes on termination, document replacement or owner teardown. GC cells stay on
their own threads. The bounded owner broker shares webRequest admission and relays
custom-protocol packets with body credit/cancellation. Six actual local macOS
controls cover same-origin imports/HTTP, asynchronous header edits, nested workers
and stale decisions after worker/parent termination or navigation. Broader worker
origins/methods/platforms remain open, and original Workbench worker-service
acceptance must still be established.

Acceptance must include a genuine module Blob Worker under installed webRequest
listeners, then its original custom-protocol imports, plus denied HTTP/custom
requests and worker/owner teardown. Do not close the Workbench worker TODO from
source inspection or a standalone Blob success, and do not add a Code-OSS loader
hack to conceal the missing framework scope.

## Replacement order

1. Replace active runtime blockers in Mite/Firefly first. Re-run the unchanged
   consumer before adding another source exception.
2. Verify the unchanged CA-18 diff consumer against the implemented workers,
   and prioritize CA-15–17 genuine debug/process semantics over accumulating
   more lazy imports or flag omissions. Keep unavailable capabilities explicit
   while these are open.
3. Retire package loader ports through an upstream alternate-runtime contract or a
   genuine compatible native interface. Do not implement Node/V8 identity or load
   an incompatible binary merely to erase a manifest entry.
4. Restore deferred user features individually: paste, remote resources, webviews,
   display capture, updates and TouchBar each need their own real acceptance.
5. Only claim unchanged Code-OSS acceptance when the required overlays are gone or
   accepted upstream, the original application paths run, and actual open/edit/save
   and extension behavior pass. Current startup milestones do not meet that gate.

## Retiring an existing CA-18 diagnostic stage

A fresh overlay no longer contains either the diff service replacement or its
owned helper. Existing stages must retire only this known ownership before normal
refresh; the generic orphan-output and package-preservation guards stay strict.
The stage owner performs this migration after stopping its application processes.
`node tooling/code_oss/retire-diff-worker.mjs STAGE` verifies and reports the plan
without writes. Add `--apply` only for the narrow stage-helper retirement; the
canonical overlay update and full compiler refresh remain separate owner actions.
The tool retains an original manifest backup and a retirement journal.

1. Verify the complete existing canonical overlay and `verifiedRefresh(stage)`;
   verify all six package adapters and their sidecars/audits as usual. Preserve
   backups of both original completion manifests. Refuse symlinks, edited bytes,
   unknown ownership or any additional removed output.
2. Require the old-to-new overlay path difference to be exactly
   `src/vs/platform/agentHost/node/diffComputeService.ts` and
   `src/vs/base/common/elytraDiffWorker.ts`. Their old output SHA-256 values must
   respectively be `e1073d3dfb6289e0c3b4851a130040f49f5d2454e355d47e2719a27cae6bf1a7`
   and `c7062426dc4b286a0f49975c35c3d1682b8d6347514034b747f8ab0d636cf6bf`.
3. Require exactly one old stage input for that helper, with the latter source
   hash and output `src/vs/base/common/elytraDiffWorker.js`, whose SHA-256 is
   `ec3c7d0c4867646e4e94653cd10bf44aed893a9a382556bdfcc35529ca238cab`.
   Retire only this verified compiled helper and its input record. Leave the old
   diff-service input/output record in place for normal verified replacement.
   Make the old completion manifest unavailable before mutation; publish the
   narrowly revised intermediate record only after that one removal succeeds.
4. Run the canonical compiler `--refresh` with the fresh overlay and unchanged
   package selections. It recompiles the diff service from the original pinned
   source (`d33579abe20a405fdc4737d3e7ef2367eadbc41b7d5854b5fe30f77a78bf74de`).
   Preserve all six package-adaptation records byte-for-byte. Do not bypass checks
   by rewriting the entire stage's provenance or adopting unrecorded files.
5. Retire those two verified files from the canonical overlay, copy the fresh
   overlay/manifest and reverify both ownership sets. Confirm the retired helper
   is absent and the compiled original diff service imports the real Worker.
   Original worker operations now pass CA-18-V; actual Workbench integration remains CA-18-I.


## CA-29: retired extension scanner diagnostics

- [x] Underlying framework cause fixed in `93d2037`: main-to-renderer event
  admission now queues bounded bursts rather than exhausting active IPC credit.
  The actual instrumented application scan subsequently found all 60 staged
  static built-in extensions.
- [x] Source retirement: the overlay option/imports and active logger helper are
  removed. Normal compilation selects the original scanner bytes, SHA-256
  `572182f1b3a3f10b2301d645bbaebfde27dbfc215d8e22b1f464f16339d78f48`.
- [x] Retired the existing diagnostic stage and canonical overlay through exact
  owned migration, then ordinary verified refresh. The actual offscreen run
  reports all 60 system extensions with zero scanner instrumentation markers.
  The scanner input has the original SHA above; the compiled helper is absent,
  all six package adapters and the 558-file built-in inventory still verify.
  Evidence: `scanner-retirement-{controls,refresh}.log` and
  `codeoss-scanner-retired-start.log` in the active review build directory.
  The superseded 4.7 MB owned backup was removed after verification; the compact
  transaction journal remains. Later port-frame failure and editor acceptance
  remain open.

WHY it existed: after staging the real static extensions, the shared process
remained alive while initialization waited. CA-29 temporarily added bounded
before/after phase counters around original scanner statements. It added no
paths, payloads, retries, replacement results, timers or keepalives. Its original
source transformation is retained only in `scanner_diagnostics.py` for exact
historical reversal tests; no active overlay imports it. The old flag is no
longer accepted.

`retire-scanner-diagnostics.mjs STAGE OVERLAY` is read-only by default. It requires
both physical canonical directories, verifies the complete compiled stage,
all six package adapters/manifests/additional audit files, the independently
sealed built-in resource inventory, and every canonical overlay file. The old
overlay must exactly equal the compiled stage's recorded adaptation provenance.
The scanner/helper source/output hashes and the CA-29 disclosure are exact
constants, not a generic permission to remove owned outputs.

After stopping all applications using the stage, the owner may add `--apply`.
The transaction takes an exclusive non-stealing lock and rechecks both sets.
It preserves a bounded original manifest/helper/scanner backup and journal,
removes both completion claims before mutation, retires only the compiled helper
and its input record, and removes only the two diagnostic overlay files/records
and CA-29 disclosure. Every unrelated compiled-manifest byte and all six package
records remain unchanged. The original scanner compiled record stays owned until
ordinary verified refresh replaces it from the pinned unmodified source.
Interrupted operations fail closed and retain their backups for inspection;
Finder metadata is preserved. No generic orphan/collision checks are relaxed.

```sh
node tooling/code_oss/retire-scanner-diagnostics.mjs STAGE OVERLAY
# Owner only, after reviewing that exact plan and stopping its applications:
node tooling/code_oss/retire-scanner-diagnostics.mjs STAGE OVERLAY --apply
```

Then regenerate the canonical overlay without the retired flag and run normal
compiler `--refresh` with the same six package selections. Verify the helper is
absent, the scanner input uses the original SHA above, the static extension
inventory still passes, and unchanged scanning actually completes. Keep the
compact backup/journal until that verification; clean up only the superseded
owned backup afterward.

Focused controls use the real stage/overlay as **read-only** inputs and mutate
only a compact temporary fixture:

```sh
python3 tooling/tests/test_code_oss_scanner_diagnostics.py --source PINNED_SOURCE
node tooling/code_oss/test-retire-scanner-diagnostics.mjs STAGE OVERLAY
```
