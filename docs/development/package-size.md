# Package size: measurements and remaining work

Size is measured from actual app files, excluding symlink aliases. Compression and
filesystem allocation are different measurements. SIZE.json records uncompressed
bundle/component bytes; the CI release report also records archive bytes. A package
with fewer bytes still has to pass native behavior, relocation and security gates.

The macOS workflow records bundle bytes after packaging and archive bytes
after compression. The job summary includes available measurements and
the exact build profile when a later acceptance step fails. A successful
job is required to upload the release archives.

## Measured baseline

Local macOS ARM64, source 6c3bc8f, Ladybird 51ef0d743ceca25863847f8cea208c1c6f7031ce,
Release Mite/Firefly, production dependencies, browser bundling and stripped local/
debug symbols. These are a baseline before the separate Ladybird update, not a
claim about every future build or platform.

| Output | Actual uncompressed file bytes |
| --- | ---: |
| Earlier Designer candidate | 466.2 MiB |
| Regenerated bundled Designer | 249.8 MiB |
| Firefly hello-world framework bundle | 215.7 MiB |
| Installed Electron 45.2.3 reference app, without Designer | 252.6 MiB |

The reference comparison is scoped: Electron is a development test installation,
not an equivalently configured packaged Designer. It is never shipped in Firefly.
No general size, performance or memory advantage is inferred from these figures.

## Are Mite and Firefly duplicating the engine?

The Designer app has a Firefly executable and renderer helpers, with **no separate
Mite CLI** inside that app. The independent Mite CLI is a separate release artifact.
In the Firefly build, upstream's LibJS target delegates to LibWeb; our runtime graph
explicitly selects that target instead of linking the standalone LibJS variant.

The installed .dylib version aliases are symlinks to one physical file. Helpers use
the shared libraries; the packager does not copy a full LibWeb per helper. An audit
of defined public JS/GC symbols found no overlap between the Firefly executable and
LibWeb's engine definitions, apart from the different glue each host needs.

There **is** duplicate static crypto code: Firefly and liblagom-crypto share 903
public OpenSSL symbol definitions in this baseline. This identifies a consolidation
candidate, not a byte-saving estimate. Changing linkage needs a deliberate shared
provider/build configuration and independent Mite packaging/behavior tests; relying
on accidental exported symbols from another library is not a stable API.

The updated Ladybird pin also exposed duplicate Rust dependency definitions in
the **standalone Mite** Windows link: separate static archives carry common
Unicode/regex crates. Our standalone build now links one owned aggregate Cargo
archive, retaining upstream FFI headers and initializers. This is distinct from
duplicating an entire engine in a Firefly app. The local macOS Release CLI grew
from 51,254,056 to 51,286,136 bytes before packaging/stripping (about 31 KiB), so
this fix is **not a measured size saving**. Native Windows acceptance remains
pending. See [ADR 0057](../architecture/0057-standalone-rust-aggregation.md).

The later local candidate using Ladybird
97ad425b5125f20c516e1a8d3b5bb02f391fc975 measures 249.43 MiB for Designer and
215.30 MiB for the framework. It does not include a new crypto/LTO optimization.

## What dominates the remaining framework?

| Component | Approximate baseline size / observation |
| --- | --- |
| LibWeb dylib | 54.9 MiB after stripping |
| Unicode dylib | 37.6 MiB; about 32 MiB is constant data, not debug symbols |
| All main/helper executables | 44.3 MiB |
| Dependency notices and engine resources | 23.6 MiB |
| Other libraries/signatures/metadata | Remainder of the 215.7 MiB bundle |

The link-closure audit found only one unreferenced physical dylib, wakelock, about
34 KiB. Blindly deleting libraries is therefore not a meaningful size strategy, and
link closure alone does not prove optional runtime loads are unnecessary.

## Optimization candidates

- Evaluate LTO and size-oriented native/Rust compiler settings against this measured
  baseline. The owned renderer/release drivers now accept --lto; release defaults
  remain off; the full local result below shows a framework size increase. Local macOS C++ ThinLTO reduces
  the standalone unstripped Mite CLI from 51,286,136 to 50,675,688 bytes (610,448
  bytes, about 596 KiB), with all 37 runtime tests passing. This is not a measured
  reduction of the framework yet. Linker dead stripping is already enabled.
- Consolidate repeated static dependencies where platform/linker semantics and the
  standalone runtime permit it; preserve one consistent crypto provider.
- Consider explicit feature profiles for resources/media/PDF/RTC only with documented
  unavailable features and native tests. Do not remove helpers silently.
- Review notice inventories against actually distributed dependencies while preserving
  all required notices; current collection is deliberately broad and not a full audit.
- Continue browser-asset graph checks as optional Designer features gain coverage.
  Keep --no-bundle for investigating dynamic module paths outside measured workflows.

The explicit --optimize-size experiment now selects a checked C++ -Oz (/O1 on
MSVC-compatible drivers) profile independently of LTO. Rust and prebuilt
dependencies are unchanged. With the null-deallocation adapter in
[ADR 0058](../architecture/0058-null-safe-execution-context-deallocation.md), the
local CLI passes 38 tests and measures 50,793,784 unstripped bytes, versus the
51,286,136-byte non-LTO baseline. The complete local framework/sample result below
also passes; hosted profile acceptance is still pending and defaults stay off. See
[ADR 0059](../architecture/0059-explicit-cpp-size-profile.md) for scope and guards.

Unicode data cannot simply be removed while retaining the same Intl/text behavior.
Compressing downloads helps transfer size but does not reduce the installed app.
Every experiment must record build configuration, exact bytes, passed tests and
remaining functionality/platform limits. Ladybird stays unmodified.

## C++ LTO result on the updated pin

The local 0.1.0-lto.1 experiment at a377d04, using Ladybird 97ad425b5125f20c516e1a8d3b5bb02f391fc975,
passes all 37 Mite suites, Firefly/Electron, renderer/compositor/process, isolation
and helper gates, plus the real Designer edit/Monaco/window-control checks before
and after packaging. The package is clean Release/Release with cppLTO ON for both
projects, production bundled assets, stripped symbols and valid ad-hoc signatures.
All packaged file hashes are verified.

| Local package | Earlier non-LTO candidate (004b7fe) | LTO experiment (a377d04) |
| --- | ---: | ---: |
| Framework | 215.30 MiB | 216.72 MiB |
| Designer | 249.43 MiB | 250.86 MiB |

This is a comparison of recorded local candidates, not a hosted release or an
identical-commit A/B benchmark. The intervening standalone Rust/header changes do
not introduce a new Firefly feature; actual payload modes/pins are recorded in
each BUILD.json. Application assets are byte-count identical. Native executables
shrink 612,128 bytes, while shared libraries grow 2,136,720 bytes, dominated by
LibWeb (+1,981,504 bytes). Notices also differ by -30,007 archive bytes; both
inventories contain 350 Rust packages and all fallback source-archive payloads
match, so this is not removed notice/source content. Net framework
growth is 1,494,585 bytes (1.43 MiB), despite the smaller standalone Mite CLI.

Keep --lto optional and release defaults off. C++ LTO alone is not a demonstrated
framework-size optimization on this host. No runtime performance conclusion is
drawn. The candidate lives in build/designer-lto-experiment; it is not a published
alpha. Next experiments should measure size-oriented compilation or deliberate
shared crypto linkage, without removing supported Unicode/resources or helpers.

## Checked C++ size-profile result

The clean local 0.1.0-size.1 candidate at 5625bfb uses the same Ladybird pin,
Release/Release, production bundled assets and stripped symbols. C++ size
optimization is ON (-Oz) for both projects and LTO is OFF. The adapted renderer
passes Firefly/Electron, compositor/process, isolation and helper gates. The real
Designer edit/Monaco/HTML window controls pass before packaging and again through
the relocated .app launcher. All 7190 file hashes and strict ad-hoc signatures
verify. This is a local tested candidate, not a hosted release.

| Recorded local candidate | Framework | Designer |
| --- | ---: | ---: |
| Default Release, 004b7fe | 215.30 MiB | 249.43 MiB |
| C++ LTO, a377d04 | 216.72 MiB | 250.86 MiB |
| C++ size profile, 5625bfb | **202.72 MiB** | **236.85 MiB** |

The size-profile package contains 212,568,119 framework bytes and 248,359,227
Designer bytes. That is 13,189,175 bytes (12.58 MiB) below the earlier default
candidate: 5.84% of the framework, 5.04% of Designer. Native executables shrink
591,136 bytes and shared libraries 12,568,032 bytes, including 8,979,552 from
LibWeb. Application/resource bytes and helper inventory are unchanged. Notice
archives differ by 30,007 bytes; the same Rust inventory and all 19 fallback
source-archive payloads are retained.

As above, this compares recorded candidates with different source IDs, including
the intervening null-deallocation integration fix. It is not an identical-commit
A/B benchmark, performance/memory claim or complete compatibility certification.
No supported feature, Unicode policy, resource or helper was removed by the profile.
The working app is at build/designer-size-experiment/Web Component Designer.app.
Use --optimize-size for the explicit local/manual hosted experiment; defaults remain
off until native hosted profile acceptance. Windows profile/runtime and desktop
Linux/Windows packaging remain separate work.

## Rust notice inventory audit

The current packager deliberately collects a broad workspace inventory. A read-only
audit can compare it with Cargo's target-filtered default/all-feature union:

```sh
python3 tooling/audit_rust_notices.py \
  --notices build/designer-size-experiment/licenses \
  --target aarch64-apple-darwin --output build/rust-notice-audit.json
```

The audit keeps all workspace roots and all dependency kinds, including build/dev
tools. It checks full workspace feature expansion and treats Cargo package IDs as
opaque. The baseline must match the current Ladybird pin. Commands are offline and
locked; the report records the exact metadata commands and changes no notices.
See [Cargo's metadata contract](https://doc.rust-lang.org/cargo/commands/cargo-metadata.html).

On the recorded 350-package candidate, the unfiltered feature union contains 402
external packages and the ARM64 macOS union contains 316. Comparing that union with
the actual candidate identifies 51 excluded candidates (7,680,055 notice/archive
bytes, 7.32 MiB gross), including large Windows import-library source archives,
and 17 additional feature candidates. These counts are not a verified distribution
inventory or net saving. Actual target/host, build flags, selected roots/features
and generated-code inputs still need matching before changing packaging. The report
therefore records analysisOnly, noticesRemoved=false and netSavingBytes=null.
The tested 202.72 / 236.85 MiB apps remain unchanged.

## Repeat a measurement

New macOS ARM64 release builds use a fixed Apple M1 CPU baseline for both projects
([ADR 0063](../architecture/0063-macos-release-cpu-baseline.md)). The older local
measurements above used native CPU compilation. Do not relabel those packages or
attribute a size difference to optimization alone when the CPU baseline also
changes; record cpuBaseline from BUILD.json alongside the size/LTO profiles.

```sh
python3 - <<'PY'
import sys
sys.path.insert(0, 'tooling')
from package_size import bundle_size
print(bundle_size('build/designer-verified-release/Web Component Designer.app'))
PY
```

Use otool -L for the actual native dependency graph and nm -gU for defined public
symbols on macOS. Symbol counts alone are not code size. See the
[packaging guide](../guides/packaging.md) and [release workflow](releases.md).

## One explicit OpenSSL provider (local macOS ARM64 experiment)

The current preload-capable size-profile baseline contains repeated OpenSSL
implementation code in Firefly, WebWorker, LibCrypto and LibTLS. An audit of all
physical app binaries finds 3,946 repeated externally visible OpenSSL symbol names
(7,890 redundant definitions), using the actual pinned static SSL/Crypto archives
as its symbol inventory. These are symbol counts, not byte estimates. The earlier
903-symbol observation above was a narrower baseline/sample.

The optional --shared-openssl renderer/release mode creates libfirefly-openssl.dylib
from those same pinned OpenSSL 3.6.5 archives. The owned build integration redirects
all graph consumers to that explicit provider; it preserves the full archive API
instead of relying on incidental LibCrypto exports. Standalone Mite keeps its
independent link graph. No Ladybird source or dependency version changes.

The locally tested comparison uses Release, -Oz ON, LTO OFF and the same application
assets/native CPU settings as the c517096 preload package. Renderer CPU baseline is
native/OFF; standalone Mite uses its recorded M1 baseline. This is a local experiment,
not the hosted M1 package result or a performance/memory benchmark.

| Recorded local configuration | Framework bytes | Framework MiB | Designer bytes | Designer MiB |
| --- | ---: | ---: | ---: | ---: |
| Preload size profile, static OpenSSL copies | 212,779,511 | 202.92 | 248,575,406 | 237.06 |
| Same profile, shared OpenSSL provider | 205,956,349 | **196.42** | 241,752,244 | **230.55** |

The app saves **6,823,162 bytes (6.51 MiB)**: executables shrink 7,357,200 bytes,
shared libraries grow 533,888 bytes including the new 5,905,408-byte provider, and
signature metadata grows 150 bytes. Application, resources and notice byte counts
are unchanged. The 19 license source archives have identical decompressed content
but different gzip metadata; the Apple asset catalog is rebuilt and also differs
in bytes. This is not a bit-for-bit reproducibility claim, and those same-size
resource/notice changes do not account for the measured saving.
The full-provider audit finds 10,927 pinned external definitions, all in one physical
library, zero duplicated names and 16 direct native consumers. Mach-O private
externals are excluded on both sides; the linker can correctly localize those.

Native validation covers all four Firefly/renderer/SDK/helper groups, production
preloads, actual Designer edit/Monaco/window controls and relocated app launch.
A separate native provider test verifies a SHA-256 known answer, trusted/hostname-
verified TLS 1.2 and 1.3 encrypted binary round trips, and wrong-hostname rejection.
This tests the linked provider; it does not implement Mite HTTPS/TLS APIs.
The packaged audit fails if definitions remain elsewhere, the physical provider is
missing, its input API is incomplete or main/engine consumers do not link it.

```sh
python3 tooling/build_renderer.py --target firefly --optimize-size --shared-openssl
cmake --build build/renderer --target check-firefly check-firefly-renderer check-firefly-isolation check-firefly-renderer-helper --parallel 3
python3 tooling/audit_openssl.py \
  --app 'build/shared-openssl final relocated é文/Web Component Designer.app' \
  --require-shared --output build/openssl-shared-audit.json
```

Release builds accept the same --shared-openssl flag; the macOS workflow exposes
it as an opt-in input. BUILD.json records the selection and packaging runs the
required shared-provider audit for both apps. Defaults remain OFF; the first hosted acceptance is recorded below. Newer
source snapshots still require their own complete gates. Native Windows/Linux and macOS x64 profiles are not enabled. See
[ADR 0069](../architecture/0069-shared-openssl-provider.md).

## First hosted size-profile/shared-provider acceptance

The full macOS [run 42161235765](https://github.com/jogibear9988/elytra/actions/runs/42161235765)
at fd2124e154c438fb312e859d6fdfe42e22a8844d now passes compilation, every native
runtime/renderer/isolation/helper/provider gate, actual Designer editing/window
controls, relocated bundle launch and packaging. Its alpha job is skipped because
publish_alpha was false. This is a verified Actions artifact, not a newly published
release or current-master acceptance.

Download artifact 13481625336 through the Actions run above. Its archive SHA-256 is
678d9ddcf9242ac8488a93a42cce07655aee42ad93b9de8ffbbfe19e4bb53514.
The downloaded artifact and all inner archive checksums verify. Each archive's
root BUILD.json records the same clean source, Release/Release, M1 baseline ON/ON,
-Oz ON/ON, C++ LTO OFF/OFF, production npm dependencies, stripped symbols and
sharedOpenSSL ON. Preserve its original 0.1.0-dev.37 metadata/filenames.

| Hosted package | Uncompressed bytes | MiB | Download ZIP bytes |
| --- | ---: | ---: | ---: |
| Firefly | 205,458,549 | **195.94** | 98,218,961 |
| Web Component Designer | 241,227,249 | **230.05** | 110,211,255 |

The separate Mite ZIP is 30,194,701 bytes. The first published alpha's framework was
215.27 MiB; these source snapshots also differ in preload/integration code, so the
whole size difference is not an isolated optimization benchmark. The local
same-source provider experiment above remains the evidence for that component's
6.51-MiB saving. No new Windows/Linux/macOS x64 or notarization claim follows.
Newer ESM/gallery/wire/HMAC work needs its own complete hosted artifact acceptance.


## Updated hosted profile after HTTP and crash-fixture work

The complete optimized/shared-provider macOS
[run 42345882824](https://github.com/jogibear9988/elytra/actions/runs/42345882824),
job 128323403936, succeeds at `85557bec320efebeffbaf238cfc76d5c50d17a35`.
It passes 65 runtime suites, native desktop/isolation/helper/provider/IPC budget,
crash replacement and deadline gates, plus actual Designer editing, Monaco and
window controls after packaging/relocation. Alpha publication was disabled.
This remains an Actions artifact, not an overwrite of the published Alpha 2.

Artifact 13564569254 has SHA-256
`a90b2d8ff69c7a723b4859f95727f22aa4077ffd05e703d8d48162209e91cf60`.
The downloaded artifact and all four manifest-listed file hashes verify. Each
archive's BUILD.json records that clean source, Release/Release, stripped symbols,
production dependencies, M1 baseline ON/ON, -Oz ON/ON, C++ LTO OFF/OFF and shared
OpenSSL ON. Preserve its original `0.1.0-dev.121` metadata and filenames.

| Hosted package | Uncompressed bytes | MiB | Download ZIP bytes |
| --- | ---: | ---: | ---: |
| Firefly | 205,745,925 | **196.21** | 98,262,228 |
| Web Component Designer | 241,516,362 | **230.33** | 110,255,070 |

The standalone Mite ZIP is 30,766,914 bytes. The already published default-profile
Alpha 2 framework/Designer were 216.74/250.85 MiB. These also differ in source;
this is a practical artifact comparison, not an isolated optimization benchmark.
This acceptance predates subsequent native bridge/world-job/TCP refactors and
does not establish the new Linux package, Windows desktop, notarization or older
macOS compatibility. Newer source builds retain their own native gates.

## Browser branding in macOS app bundles

Firefly packages the engine resources without the Ladybird desktop app's
top-level `Assets.car` and `app_icon.icns`. Firefly's generated bundle
metadata does not reference these browser graphics. The native helper
inventory, engine resources, fonts and dylib dependencies retain their
existing handling.

The local macOS ARM64 Designer uses production bundled web assets and
stripped native code from the Ladybird `677f1ade2` SDK. Its uncompressed
bundle contains 290,152,835 bytes (276.71 MiB). The omitted branding
accounts for 1,968,338 source bytes (1.88 MiB). This local build used
the standard Release compiler profile. It also includes the follow-up
Designer asset pruning, so the change from earlier totals is not an
isolated measurement of the branding change.
