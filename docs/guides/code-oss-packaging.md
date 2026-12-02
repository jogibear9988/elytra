# Package the partial Code-OSS sample

This is an experimental macOS ARM64 sample pipeline, not a full Electron or VS Code
release. The application runs on Firefly/Mite with LibWeb/LibJS. Node, pnpm and
esbuild are build tools only; there is no packaged Node/V8/Electron engine fallback.

The signed macOS ARM64 preview at Ladybird `677f1ade2` passed the same-window
folder switch, CommonJS extension activation, file save and Bash terminal
through the bundled launcher with Code-OSS's default title bar. An earlier
native-title-bar preview also passed **File → Open Folder…** through the
Cocoa picker. Hosted release archive acceptance is pending.

The [Code-OSS compatibility record](../compatibility/vscode.md) distinguishes earlier
controlled editor/terminal workflows, a visible macOS Welcome workbench and the
remaining general input/extension/startup limitations.

## Inputs and build

Build the native runtime/framework and install the repository's locked build tools
as described in [getting started](../getting-started.md) and the
[release guide](../development/releases.md). Keep one current source/dependency tree
and one current output instead of retaining a full copy for every attempt.

```sh
python3 tooling/build_code_oss.py \
  --source build/code-oss-git-source \
  --dependencies build/code-oss-dependencies \
  --overlay build/code-oss-release-overlay \
  --output build/code-oss-app
```

Select a fresh source location or an existing **clean Git checkout whose own root
is that exact path**. An extracted archive nested inside another repository is not
a Git source input. The builder checks the exact official remote, fetches the
recorded full commit and checks it out detached. It refuses other source changes;
Finder `.DS_Store` metadata is excluded from this source-dirty check and preserved.
It does not fetch or check out a parent repository discovered by `git -C` traversal.

The revision, official archive hash and static-extension inventory are pinned in
[the builtin-extension manifest](../../tooling/code_oss/builtin-extensions-pin.json).
The matching source archive is independently size/hash checked before static
extensions are staged. The selected compiler/adapter/dependency inputs also have
pinned-source checks. A verified existing dependency tree may be reused only for
the matching source, installed state, platform and architecture. Dependency
lifecycle scripts remain disabled.

Output and overlay must be fresh, separate trees. Existing outputs are refused;
this command does not silently refresh or merge a release stage. Remove only
superseded **owned** outputs after their native processes have stopped, preserving
source changes, registered worktrees, accepted packages and Finder metadata.
Do not delete an existing archive-source tree just to make it look like the required
Git checkout; choose the intended input explicitly.

The compiler stages real JavaScript, renderer assets, CSS discovery inventory and
NLS data, along with the selected native compatibility package adapters. The
maintained `main.mjs` selects the source-derived development renderer using
`VSCODE_DEV=1` and the explicit local-desktop policy. It supplies Code-OSS's
`--disable-crash-reporter` flag because its default startup requests suppression
of the OS crash handler. Firefly rejects that option. The package Launcher
supplies the limited Electron import alias.

For the pinned `@vscode/spdlog` loader, the stage selects an owned file
logger under Mite. The original Code-OSS log consumer writes to the
requested files with its usual level filter and timestamp format. The
adapter also supports plain messages and bounded size-based rotation.
Both logger factories submit each record before returning from its log
method. The package's native addon version, custom format patterns and
stdout logger are outside this compatibility surface.

## Seal and relocation

`BUILD.json` identifies the exact upstream revision, compilation metadata hash,
sealed inventory hash and built-in extension counts. It explicitly records
`desktopAcceptance: 'not-established-by-build'`.
`ELYTRA-SAMPLE-FILES.json` inventories physical payload byte hashes, lengths,
executable-bit records and relative link targets. The maintained entry and
required renderer/NLS compile modes are checked separately.

`BUILD.json`, the inventory, `ELYTRA-COMPILE.json`, `package.json` and `main.mjs`
must be physical regular files. Internal or external symlink aliases for these
authorities are rejected before they are read. Dependency aliases inside the tree,
including pnpm links and `out → src`, remain genuine relative links. Absolute,
dangling or escaping links, payload changes, missing files and unrecorded additions
are rejected. Finder metadata is excluded from the seal.
The verifier also checks the pinned original device ID package files, including
its loader, storage implementation and license, against their upstream hashes.
The Windows sample entry resolves the original storage file's exact native
request to a Firefly main-process binding for the Windows registry. Other
native addon requests follow the normal unsupported-addon path. The owned
entry is part of the sample seal, so stages from before this change need a
fresh build. The native Windows Mite host passed the original package's UUID
generation, real registry readback and native-addon refusal for a different
caller. The native Windows desktop and release packaging still require
acceptance. [Windows runtime acceptance](https://github.com/jogibear9988/elytra/actions/runs/46786022489)

Executable-bit inventory checks describe the native mode reported by the host.
Windows Python `chmod` does not provide POSIX execute-bit semantics; a source-only
Windows check is not execute-ACL, PE, desktop or package acceptance.

```sh
python3 tooling/package_macos.py \
  --mite-build build/release-mite --renderer-build build/renderer \
  --designer build/designer-app --code-oss build/code-oss-app \
  --output build/release-stage --version 0.1.0 \
  --dependencies production --symbols stripped
```

The packager verifies the sample before copying and again inside
`Code-OSS.app/Contents/Resources/app`. It preserves internal relative links and
physical runtime resources, stages the actual helper/library closure and checks
the limited Electron-alias build policy. Existing native dependency, entitlement,
RPATH, signing and bundle-size checks still apply. These checks cannot be replaced
by the JavaScript seal. The package is ad-hoc signed, not notarized; older-host,
installer and update support remain unverified.

## Open the macOS preview

Use an isolated profile. Builds with `BrowserWindow.setSheetOffset()` can use
Code-OSS's default title bar. For an older preview, set
`"window.titleBarStyle": "native"` in the preview profile's settings.
Run the following from the package directory, or set `app` to the absolute path
of your unpacked bundle.

```sh
app="$PWD/Code-OSS.app"
state="$(mktemp -d /tmp/ef-codeoss.XXXXXX)"
mkdir -p "$state/profile/User" "$state/extensions" "$state/shared" \
  "$state/agent-plugins" "$state/agents-data" "$state/agents-extensions" "$state/xdg"
printf '%s\n' '{"workbench.startupEditor":"welcomePage"}' > "$state/profile/User/settings.json"
(
  cd "$app/Contents/Resources/app" || exit
  QT_QPA_PLATFORM=cocoa XDG_CONFIG_HOME="$state/xdg" \
    XDG_DATA_HOME="$state/xdg" XDG_CACHE_HOME="$state/xdg" \
    "$app/Contents/MacOS/Launcher" \
    --user-data-dir "$state/profile" --extensions-dir "$state/extensions" \
    --shared-data-dir "$state/shared" --agent-plugins-dir "$state/agent-plugins" \
    --agents-user-data-dir "$state/agents-data" --agents-extensions-dir "$state/agents-extensions" \
    --new-window
)
```

The CLI options keep the preview's settings, extensions, shared storage and
agent directories under the temporary directory. The runtime checks that the
profile directory already exists.

Release acceptance enables `--startup-diagnostics` for the offscreen and Cocoa
workbench runs. The test prints a `CODE_OSS_STARTUP` summary and saves it as
`startup.json` in its test state directory. Only fixed native navigation,
document and protocol milestone counts appear in the summary. They cover
output written before process cleanup, so shutdown messages cannot be
mistaken for a startup milestone. The same extension, editor and terminal
assertions still decide acceptance.

## JSON language extension acceptance

The editor acceptance fixture can load the original desktop JSON extension
from the same Code-OSS pin. The preparation command copies the pinned source,
installs its frozen production dependencies without lifecycle scripts, and
compiles its original client and server entries. The extension stays in a
separate development workspace.

```sh
python3 tooling/code_oss/prepare_json_language_extension.py \
  --source build/code-oss-source --output build/code-oss-json-extension
python3 tooling/tests/test_code_oss_workbench.py \
  --stage build/code-oss-app --firefly build/renderer/bin/firefly-view-offscreen \
  --extension-format commonjs --sample-entry \
  --json-language-extension build/code-oss-json-extension/extensions/json-language-features
```

The optional check opens a JSON document with an inline schema, observes a
schema error, edits the document, checks that the diagnostic clears, resolves
symbols through Code-OSS and verifies the saved file. The fixture uses an
isolated profile with downloads of JSON schemas disabled. This focused check
passed on macOS ARM64 with the offscreen runtime.

For the built-in version, pass `--with-json-extension` to
`tooling/build_code_oss.py`, then use `--builtin-json-language` in the
workbench fixture. The app contains the original JSON manifest, client and
server with their bundled production dependencies and license notices.
Its built-in receipt records 60 static extensions, the compiled JSON
extension, and 34 source extensions awaiting build outputs. The macOS
release driver enables this package layout and runs the focused JSON
check through the extracted Cocoa Launcher.

## Workspace file watching

The native sample uses the pinned `@parcel/watcher` package wrapper and
Mite's recursive native `fs.watch` backend. The staged binding converts
events into create, update and delete notifications and keeps Parcel's
ignore handling. It also provides bounded directory snapshots for the
consumer's explicit polling mode. The local macOS ARM64 acceptance
changes a workspace setting and reloads a file replaced by a separate
native process. The test verifies both the original edit and the
replacement bytes. Native Windows and hosted Cocoa acceptance remain
open. The new Linux inotify backend is wired into the staged watcher and
awaits native workspace acceptance.

## Native dependency size

The builder uses the prepared dependency target to omit Foundry SDK binary
images for other architectures and operating systems before sealing a native
sample. It keeps the matching target and the SDK notices. This optimization
applies to Foundry Local SDK 2.2.1 with its reviewed loader hash. A different
version, loader or unreviewed target retains the complete package. When applied,
`BUILD.json` reports the selected target and the number and bytes of files
removed under `nativePrebuildPruning`.

The builder also prunes ripgrep executables for other operating systems from
`@vscode/ripgrep-universal@1.18.0` after checking its loader hash. It keeps both
macOS architectures in the macOS sample and preserves the package's architecture
selection, JavaScript and license. `BUILD.json` reports the selected operating
system and exact removed bytes under `ripgrepPruning`.

## Windows renderer files

The native Windows sample builder puts a physical copy of the compiled
`src` files under `out`, preserving both paths the upstream renderer
uses. The seal checks identical paths and byte hashes across the two
trees, and rejects symlinks and Windows reparse points. This layout
does not require symlink privileges on the target machine. It does
increase the size of the uncompressed app.

The Windows staging component requires that seal, the production
payload and the launcher compatibility option. Local compiler and seal
controls pass. The [native Windows package fixture](https://github.com/jogibear9988/elytra/actions/runs/44996181310)
stages and relocates a synthetic sealed sample with that layout and runs
its native launcher and PE fixture. Native Code-OSS compilation, actual
desktop startup and release acceptance remain pending.

## Required native workflow

The release driver first requires the ordinary development-extension CJS workflow
against the source stage and actual offscreen frontend, using `--sample-entry`.
The original application performs extension activation, commands, document
open/show/edit/save, real parent-liveness checks and real terminal creation.
The terminal gate authenticates the owned Bash PID before `sendText`, then requires
exit 17 and independent physical output readback. A successful API Promise alone
is insufficient evidence.

After packaging and the existing native audits, the driver copies **one** signed
Code-OSS.app to an owned temporary location. It then uses the real packaged
`Contents/MacOS/Launcher` and the Cocoa provider. The fixture passes only normal
Code-OSS arguments; the Launcher supplies its own recorded `--electron-compat`
and sealed application entry. No alternate test entry is substituted.

For an explicitly selected native acceptance run, the same fixture is:

```sh
python3 tooling/tests/test_code_oss_workbench.py \
  --bundle '/relocated/Code-OSS.app' \
  --default-title-bar --workspace-switch --workspace-reload \
  --extension-format commonjs --terminal --parent-liveness \
  --state-directory /tmp/ef-release-codeoss
```

This is a real visible Cocoa acceptance, intended for the batched native CI gate
or deliberate renderer/package verification, not repeated documentation checks.
Strict deep code-signature and sample-seal checks precede launch. The main process
must be observed executing only the exact verified bundle Launcher/Firefly pair,
with matching native birth/UID/owned-tree identity. Existing descendant cleanup,
nonce-bound extension results, saved-document bytes and terminal checks remain
required. The workspace switch also exercises filename and text search with a
Unicode filename and include and exclude globs. A different executable, timeout,
missing result, failed physical readback or unconfirmed cleanup fails the gate. Logs are redacted after processes stop;
failed ownership/cleanup retains private evidence instead of declaring success.

The temporary relocated copy is removed only after successful acceptance. Failure
retains the sole owned copy for investigation rather than deleting potentially
live executable/resources. The signed local `677f1ade2` build passed with the
default title bar and exited without forced cleanup. Both extension hosts
reported the configured IPv4-first DNS order. The hosted release SDK still
needs to pass this gate.

## Artifacts and remaining support

The Linux renderer workflow has an experimental `code_oss` dispatch
input. It compiles the sealed sample for the Linux host and exercises the
real native runtime with the offscreen frontend. The test requires a
same-window folder switch, file and text search, editor save, automatic
reload after an external replacement, workspace settings and a real
Bash terminal. Linux workbench acceptance is pending. This run does
not produce an installable Code-OSS archive.

A successful current release build creates four product archives: `mite`,
`firefly`, `web-component-designer` and `code-oss`, plus SIZE and SHA256SUMS metadata.
The promotion verifier binds their unchanged bytes and matching build/source
records to one successful trusted native workflow, then checks uploaded draft
asset names, sizes, states and server SHA-256 digests before publication.
Historical Alpha 1/2 remain their original three-product/five-asset releases.

The sample ships its static built-ins and can include the compiled desktop
JSON extension. Other runtime extensions, webviews, remote modes, native-addon
ABI compatibility and engine code cache remain unsupported or unaccepted. A Welcome workbench is not proof of all interactive
editing, menus, terminal load/failure behavior or arbitrary extensions.

Windows providers and AppContainer/broker component source do not establish a
complete Windows application or secure executable package. Full helper-role
coverage and Browser-origin broker retention/backpressure remain blockers; the
full Windows runtime stays gated. Existing Linux package experiments also retain
their recorded host/scope rather than inheriting acceptance from this macOS pipeline.
