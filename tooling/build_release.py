#!/usr/bin/env python3
"""Compile both projects and both pinned samples, test, package, and write release archives."""

import argparse
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import compiler_cache
from native_package.runtime_options import verify_libjs_revision
from verify_release_artifacts import digest

ROOT = Path(__file__).resolve().parents[1]


def run(*args, cwd=ROOT, **kwargs):
    subprocess.run(list(map(str, args)), cwd=cwd, check=True, **kwargs)


def archive_macos_product(stage, name, item, archive):
    # Keep the published wrapper name while discarding each staging copy as
    # soon as ditto has written it.
    with tempfile.TemporaryDirectory(prefix=".release-archive-", dir=archive.parent) as scratch:
        directory = Path(scratch) / f"archive-{name}"
        directory.mkdir()
        shutil.copytree(item, directory / item.name, symlinks=True)
        if name == "mite":
            shutil.copytree(stage / "share", directory / "share")
        shutil.copytree(stage / "licenses", directory / "licenses")
        shutil.copy2(stage / "BUILD.json", directory / "BUILD.json")
        provider_report = stage / f"OPENSSL-{item.stem}.json"
        if provider_report.is_file():
            shutil.copy2(provider_report, directory / "OPENSSL.json")
        hashes = {
            file.relative_to(directory).as_posix(): digest(file)
            for file in sorted(directory.rglob("*"))
            if file.is_file() and not file.is_symlink()
        }
        (directory / "SHA256SUMS.json").write_text(json.dumps(hashes, indent=2) + "\n")
        run("ditto", "-c", "-k", "--sequesterRsrc", "--keepParent", directory, archive)


def write_package_measurements(destination, build, sizes, archives=None):
    """Keep actual package sizes available independently of release acceptance."""
    if destination is None:
        return
    metadata = {
        key: build[key]
        for key in (
            "commit",
            "version",
            "cpuBaseline",
            "cppLTO",
            "cppSizeOptimization",
            "sharedOpenSSL",
        )
    }
    report = {
        "build": metadata,
        "bundles": {
            name: sizes[name]["bytes"] for name in ("Firefly", "Web Component Designer", "Code-OSS")
        },
        "archives": archives or {},
    }
    with tempfile.NamedTemporaryFile(
        mode="w", encoding="utf-8", prefix=".package-size-", dir=destination.parent, delete=False
    ) as output:
        temporary = Path(output.name)
    try:
        temporary.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        temporary.replace(destination)
    finally:
        temporary.unlink(missing_ok=True)


def verify_extracted_macos_apps(archives, revision):
    # Test the actual release bytes, in a path separate from the SDK and the
    # packaged staging tree. Keep evidence if native ownership or acceptance fails.
    relocation = Path(tempfile.mkdtemp(prefix="ef-release-apps-")).resolve()
    try:
        run("ditto", "-x", "-k", archives["mite"], relocation)
        mite = relocation / "archive-mite/bin/mite"
        verify_libjs_revision(mite, revision, cwd=relocation)

        run("ditto", "-x", "-k", archives["firefly"], relocation)
        framework = relocation / "archive-firefly/Firefly.app"
        run("codesign", "--verify", "--deep", "--strict", framework)
        verify_libjs_revision(
            framework / "Contents/MacOS/firefly", revision, firefly=True, cwd=relocation
        )
        run(framework / "Contents/MacOS/Launcher", "--smoke", cwd=relocation, timeout=40)
        shutil.rmtree(framework.parent)

        run("ditto", "-x", "-k", archives["web-component-designer"], relocation)
        designer = relocation / "archive-web-component-designer/Web Component Designer.app"
        run("codesign", "--verify", "--deep", "--strict", designer)
        run(
            sys.executable,
            ROOT / "tooling/tests/test_designer.py",
            "--mite",
            mite,
            "--app",
            designer / "Contents/Resources/app",
            "--launcher",
            designer / "Contents/MacOS/Launcher",
            cwd=relocation,
        )
        shutil.rmtree(designer.parent)
        shutil.rmtree(mite.parent.parent)

        run("ditto", "-x", "-k", archives["code-oss"], relocation)
        code_oss = relocation / "archive-code-oss/Code-OSS.app"
        run(
            sys.executable,
            "tooling/tests/test_code_oss_workbench.py",
            "--bundle",
            code_oss,
            "--default-title-bar",
            "--workspace-switch",
            "--workspace-reload",
            "--timeout",
            "150",
            "--extension-format",
            "commonjs",
            "--terminal",
            "--parent-liveness",
            "--startup-diagnostics",
            "--state-directory",
            "/tmp/ef-release-codeoss",
        )
        run(
            sys.executable,
            ROOT / "tooling/tests/test_code_oss_workbench.py",
            "--bundle",
            code_oss,
            "--default-title-bar",
            "--builtin-json-language",
            "--extension-format",
            "commonjs",
            "--timeout",
            "120",
            "--startup-diagnostics",
            "--state-directory",
            "/tmp/ef-release-json",
        )
    except Exception as error:
        raise RuntimeError(f"Extracted release acceptance failed; retained {relocation}") from error
    else:
        shutil.rmtree(relocation)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    identity = parser.add_mutually_exclusive_group(required=True)
    identity.add_argument("--tag", help="Exact existing release tag")
    identity.add_argument(
        "--snapshot", help="Version label for a non-release CI package, e.g. 0.1.0-dev.123"
    )
    parser.add_argument("--jobs", type=int, default=3)
    parser.add_argument(
        "--ccache", action="store_true", help="Reuse verified C/C++ compiler objects"
    )
    parser.add_argument(
        "--package-size-report",
        type=Path,
        help="Write measured bundle and archive bytes outside the verified release asset set",
    )
    parser.add_argument(
        "--lto",
        action="store_true",
        help="Enable C++ LTO for Mite and Firefly; run all normal release gates",
    )
    parser.add_argument(
        "--shared-openssl",
        action="store_true",
        help="Experimental macOS shared OpenSSL provider; run all native/package gates",
    )
    parser.add_argument(
        "--optimize-size",
        action="store_true",
        help="Use the C++ size optimization profile for both projects; keep all release gates",
    )
    args = parser.parse_args()
    if args.ccache and sys.platform not in ("darwin", "linux"):
        parser.error("Compiler-cache acceptance requires a macOS/Linux Ninja build")
    try:
        cache_options = compiler_cache.arguments(args.ccache)
    except ValueError as error:
        parser.error(str(error))
    if args.shared_openssl and (sys.platform != "darwin" or platform.machine() != "arm64"):
        parser.error("--shared-openssl currently requires native macOS ARM64")
    version_tag = args.tag or ("v" + args.snapshot)
    if not re.fullmatch(r"v\d+\.\d+\.\d+(?:[-+][A-Za-z0-9.-]+)?", version_tag):
        parser.error("Tag must be a version such as v0.1.0-dev.1")
    if args.jobs < 1:
        parser.error("jobs must be positive")
    if shutil.which("npm") is None:
        parser.error("Node/npm are required build tools")
    if subprocess.run(["git", "diff", "--quiet", "HEAD"], cwd=ROOT).returncode:
        parser.error("Commit tracked changes before building a release")
    if args.tag:
        tagged = subprocess.check_output(
            ["git", "rev-parse", "refs/tags/" + args.tag + "^{commit}"], cwd=ROOT, text=True
        ).strip()
        head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
        if tagged != head:
            parser.error("Release tag must match the checked-out commit")
    run(sys.executable, "tooling/tests/test_npm_payload.py")
    run(sys.executable, "tooling/bootstrap.py")
    build = ROOT / "build/release-mite"
    command = [
        "cmake",
        "-S",
        ROOT,
        "-B",
        build,
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_TESTING=ON",
        f"-DCMAKE_TOOLCHAIN_FILE={ROOT}/build/vcpkg/scripts/buildsystems/vcpkg.cmake",
        *cache_options,
    ]
    if os.name == "nt":
        command.extend(["-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl"])
    command.append(f"-DLADYBIRD_ENABLE_LTO={'ON' if args.lto else 'OFF'}")
    command.append(f"-DELYTRA_OPTIMIZE_SIZE={'ON' if args.optimize_size else 'OFF'}")
    baseline_cpu = sys.platform == "darwin" and platform.machine() == "arm64"
    command.append(f"-DLADYBIRD_BASELINE_CPU_TARGET={'ON' if baseline_cpu else 'OFF'}")
    run(*command)
    if args.ccache:
        compiler_cache.check(build, "mite")
    if baseline_cpu:
        run(sys.executable, "tooling/check_macos_cpu.py", "--build", build)
    if args.optimize_size:
        run(sys.executable, "tooling/check_size_optimization.py", "--build", build)
    run("cmake", "--build", build, "--target", "mite", "--parallel", args.jobs)
    npm = shutil.which("npm.cmd" if os.name == "nt" else "npm")
    run(
        npm, "ci", "--ignore-scripts", "--no-audit", "--no-fund", "--prefix", "tooling/npm-fixtures"
    )
    run(npm, "ci", "--ignore-scripts", "--no-audit", "--no-fund", "--prefix", "tooling/runtime-js")
    run(npm, "ci", "--ignore-scripts", "--no-audit", "--no-fund", "--prefix", "tooling/code_oss")
    run("ctest", "--test-dir", build, "--output-on-failure")
    # This deliberately fails on unsupported native desktop platforms. A Mite
    # binary alone must never be relabeled as a successful complete release.
    renderer_options = (["--lto"] if args.lto else []) + (
        ["--optimize-size"] if args.optimize_size else []
    )
    if args.ccache:
        renderer_options.append("--ccache")
    if args.shared_openssl:
        renderer_options.append("--shared-openssl")
    if baseline_cpu:
        renderer_options.append("--baseline-cpu")
    run(
        sys.executable,
        "tooling/build_renderer.py",
        "--target",
        "firefly",
        "--jobs",
        args.jobs,
        *renderer_options,
    )
    # No visible windows, authorization prompts, real launch/trash operations or
    # power assertions: exercise controlled dispatch/providers plus read-only OS
    # observations before the separate desktop/package acceptance batch.
    native_services = [
        "check-firefly-qt-icu",
        "check-firefly-hub-lifetime",
        "check-firefly-crash-directory",
        "check-firefly-desktop-capture-host",
        "check-firefly-desktop-capture-provider",
        "check-firefly-notification-host",
        "check-firefly-notification-provider",
        "check-firefly-power-monitor-host",
        "check-firefly-power-save-host",
        "check-firefly-power-save-unsupported",
        "check-firefly-shell-host",
        "check-firefly-fork",
        "check-firefly-shell-unavailable",
        "check-firefly-system-preferences-host",
        "check-firefly-system-preferences-unavailable",
        "check-firefly-network-state-unavailable",
        "check-firefly-theme-settings",
        "check-firefly-gpu-state",
        "check-firefly-global-shortcut-host",
        "check-firefly-global-shortcut-unavailable",
        "check-firefly-renderer-permission-policy",
        "check-firefly-renderer-session-routing",
    ]
    if sys.platform == "darwin":
        native_services.extend(
            [
                "check-firefly-notification-provider-state",
                "check-firefly-power-provider",
                "check-firefly-power-monitor-public",
                "check-firefly-power-save-blocker-provider",
                "check-firefly-shell-provider",
                "check-firefly-system-preferences-provider",
                "check-firefly-system-preferences-read-only",
                "check-firefly-network-state-provider",
                "check-firefly-global-shortcut-provider",
                "check-firefly-global-shortcut-public",
                "check-firefly-dialog-host",
                "check-firefly-dialog-provider",
                "check-firefly-dialog-message-widget",
                "check-firefly-dialog-public",
                "check-firefly-gpu-public",
                "check-firefly-gpu-process",
                "check-firefly-net-native",
                "check-firefly-net-transport",
                "check-firefly-session-permissions",
                "check-firefly-permission-boundary",
                "check-firefly-frames",
                "check-firefly-background-color",
                "check-firefly-window-constraints",
                "check-firefly-window-input",
                "check-firefly-title-bar",
                "check-firefly-web-request",
                "check-firefly-worker-fetch",
                "check-firefly-file-picker",
                "check-firefly-file-access-sessions",
                "check-firefly-file-access",
                "check-firefly-opfs-wpt",
                "check-firefly-cssom-view",
            ]
        )
    run("cmake", "--build", "build/renderer", "--target", *native_services, "--parallel", args.jobs)
    run(sys.executable, "tooling/bootstrap_electron.py")
    run(
        "cmake",
        "--build",
        "build/renderer",
        "--target",
        "check-firefly",
        "check-firefly-renderer",
        "check-firefly-isolation",
        "check-firefly-protocol-origins",
        "check-firefly-protocol-files",
        "check-firefly-protocol-fetch",
        "check-firefly-protocol-renderer",
        "check-firefly-renderer-helper",
        "--parallel",
        args.jobs,
    )
    run(sys.executable, "tooling/tests/test_example_assets.py", "--mite", build / "bin/mite")
    with tempfile.TemporaryDirectory(prefix="release-work-", dir=ROOT / "build") as directory:
        staged = package_release(args, version_tag, build, Path(directory))
        destination = ROOT / "build/release-assets"
        install_release_assets(staged, destination)
    print("Verified release assets:", destination)


def install_release_assets(staged, destination):
    """Replace the published local archives only after the staged set passes acceptance."""
    if destination.is_symlink() or (destination.exists() and not destination.is_dir()):
        raise ValueError(f"Expected a release asset directory at {destination}")

    # Keep recovery outside the temporary workspace so a failed rollback cannot
    # discard the previous release during temporary-directory cleanup.
    previous = staged.parent.with_name(staged.parent.name + "-previous")
    if previous.exists() or previous.is_symlink():
        raise ValueError(f"Recovery directory already exists at {previous}")
    if destination.exists():
        destination.rename(previous)
    try:
        staged.rename(destination)
    except OSError:
        if previous.exists():
            previous.rename(destination)
        raise
    if previous.exists():
        shutil.rmtree(previous)


def package_release(args, version_tag, build, work):
    examples = work / "desktop-examples"
    reference_examples = work / "desktop-examples-reference"
    run("node", "tooling/build_electron_examples.mjs", examples, "firefly")
    run("node", "tooling/build_electron_examples.mjs", reference_examples, "electron")
    run(
        sys.executable,
        "tooling/tests/test_electron_examples.py",
        "--firefly",
        ROOT / "build/renderer/bin/firefly",
        "--electron",
        ROOT
        / "build/electron-reference/node_modules/electron/dist/Electron.app/Contents/MacOS/Electron",
        "--firefly-apps",
        examples,
        "--electron-apps",
        reference_examples,
    )
    designer = work / "designer-app"
    run(
        sys.executable,
        "tooling/build_designer.py",
        "--output",
        designer,
        "--dependencies",
        "production",
    )
    mite = build / "bin" / ("mite.exe" if os.name == "nt" else "mite")
    run(
        sys.executable,
        "tooling/tests/test_designer.py",
        "--mite",
        mite,
        "--app",
        designer,
        "--firefly",
        ROOT / "build/renderer/bin/firefly",
    )
    code_oss = work / "code-oss-app"
    run(
        sys.executable,
        "tooling/build_code_oss.py",
        "--output",
        code_oss,
        "--overlay",
        work / "code-oss-release-overlay",
        *(["--with-json-extension"] if sys.platform == "darwin" else []),
    )
    if sys.platform == "darwin":
        run(
            "cmake",
            "--build",
            "build/renderer",
            "--target",
            "firefly-view-offscreen",
            "--parallel",
            args.jobs,
        )
        # The explicit offscreen provider is a CI fixture only. The packaged
        # entry carries no offscreen/debug environment or acceptance shortcut.
        environment = {
            key: value
            for key, value in os.environ.items()
            if not key.startswith(("FIREFLY_", "MITE_"))
        }
        run(
            sys.executable,
            "tooling/tests/test_code_oss_workbench.py",
            "--stage",
            code_oss,
            "--firefly",
            ROOT / "build/renderer/bin/firefly-view-offscreen",
            "--extension-format",
            "commonjs",
            "--terminal",
            "--parent-liveness",
            "--sample-entry",
            "--workspace-switch",
            "--workspace-reload",
            "--workspace-task",
            "--startup-diagnostics",
            "--timeout",
            "150",
            "--state-directory",
            "/tmp/ef-release-codeoss",
            env=environment,
        )
    stage = work / "release-stage"
    if sys.platform != "darwin":
        raise RuntimeError("Native desktop packaging not implemented for " + sys.platform)
    run("cargo", "fetch", "--locked", "--manifest-path", ROOT / "vendor/ladybird/Cargo.toml")
    run(
        sys.executable,
        "tooling/package_macos.py",
        "--mite-build",
        build,
        "--designer",
        designer,
        "--output",
        stage,
        "--version",
        version_tag[1:],
        "--dependencies",
        "production",
        "--symbols",
        "stripped",
        "--code-oss",
        code_oss,
    )
    metadata = json.loads((stage / "BUILD.json").read_text())
    sizes = json.loads((stage / "SIZE.json").read_text())
    write_package_measurements(args.package_size_report, metadata, sizes)
    run(
        sys.executable,
        "tooling/tests/test_public_preload.py",
        "--firefly",
        stage / "Firefly.app/Contents/MacOS/firefly",
        "--electron",
        ROOT
        / "build/electron-reference/node_modules/electron/dist/Electron.app/Contents/MacOS/Electron",
    )
    # Verify the packaged WebContent reports the same engine revision as
    # the host, through a real application-authored sandbox preload.
    run(
        sys.executable,
        "tooling/tests/test_preload_process.py",
        "--firefly",
        stage / "Code-OSS.app/Contents/MacOS/firefly",
    )
    run(
        sys.executable,
        "tooling/tests/test_hello.py",
        "--firefly",
        stage / "Firefly.app/Contents/MacOS/firefly",
        "--electron",
        ROOT
        / "build/electron-reference/node_modules/electron/dist/Electron.app/Contents/MacOS/Electron",
        "--app",
        stage / "Firefly.app/Contents/Resources/app",
    )
    # Separate runtime/framework/sample archives; all include relevant notices.
    destination = work / "release-assets"
    destination.mkdir()
    suffix = "macos-" + platform.machine().lower()
    items = [
        ("mite", stage / "bin"),
        ("firefly", stage / "Firefly.app"),
        ("web-component-designer", stage / "Web Component Designer.app"),
        ("code-oss", stage / "Code-OSS.app"),
    ]
    archives = {}
    for name, item in items:
        archive = destination / f"{name}-{version_tag}-{suffix}.zip"
        archive_macos_product(stage, name, item, archive)
        archives[name] = archive
    sizes["archives"] = {archive.name: archive.stat().st_size for archive in archives.values()}
    write_package_measurements(args.package_size_report, metadata, sizes, sizes["archives"])
    verify_extracted_macos_apps(archives, metadata["ladybird"]["revision"])
    (destination / f"SIZE-{suffix}.json").write_text(json.dumps(sizes, indent=2) + "\n")
    manifest = {file.name: digest(file) for file in destination.iterdir() if file.is_file()}
    (destination / f"SHA256SUMS-{suffix}.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return destination


if __name__ == "__main__":
    main()
