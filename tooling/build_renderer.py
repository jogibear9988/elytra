#!/usr/bin/env python3
"""Build the separate LibWebView/WebContent embedding probe, leaving Ladybird untouched."""

import argparse
from pathlib import Path
import subprocess
import os
import json
import platform
import sys

from ladybird_patches import prepare as prepare_ladybird
from firefly_dependencies import prepare
from renderer_dependencies import prepare as prepare_linux_renderer
from renderer_dependencies import prepare_linux_ffmpeg
import compiler_cache
from windows_renderer_dependencies import prepare_dav1d

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/renderer")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--configure-only", action="store_true")
    parser.add_argument(
        "--experimental-windows-runtime",
        action="store_true",
        help="Request the gated native Windows desktop graph; incomplete confinement still fails",
    )
    parser.add_argument(
        "--experimental-windows-helper-launch",
        action="store_true",
        help="Build the incomplete native Windows AppContainer helper component; not desktop acceptance",
    )
    parser.add_argument(
        "--ccache",
        action="store_true",
        help="Cache C/C++ objects; retain all native execution gates",
    )
    parser.add_argument(
        "--baseline-cpu",
        action="store_true",
        help="Use and verify the upstream macOS ARM64 or Linux x64 distribution CPU baseline",
    )
    parser.add_argument(
        "--shared-openssl",
        action="store_true",
        help="Experimental macOS renderer graph with one pinned shared OpenSSL provider",
    )
    parser.add_argument(
        "--lto",
        action="store_true",
        help="Enable C++ Release LTO; fail if the compiler/linker cannot provide it",
    )
    parser.add_argument(
        "--optimize-size",
        action="store_true",
        help="Optimize project C++ Release objects for size; Rust and prebuilt dependencies keep their profiles",
    )
    parser.add_argument(
        "--target",
        choices=[
            "firefly-renderer-probe",
            "firefly-preload-probe",
            "firefly-byte-renderer-probe",
            "firefly-window-probe",
            "firefly",
        ],
        default="firefly-renderer-probe",
    )
    args = parser.parse_args()
    if args.ccache and sys.platform not in ["darwin", "linux"]:
        parser.error("Compiler-cache acceptance currently requires a macOS/Linux Ninja build")
    try:
        cache_options = compiler_cache.arguments(args.ccache)
    except ValueError as error:
        parser.error(str(error))
    if args.shared_openssl and (
        sys.platform != "darwin" or platform.machine() != "arm64" or args.target != "firefly"
    ):
        parser.error("--shared-openssl currently requires native macOS ARM64 --target firefly")
    if args.baseline_cpu and (sys.platform, platform.machine()) not in [
        ("darwin", "arm64"),
        ("linux", "x86_64"),
    ]:
        parser.error("--baseline-cpu currently supports macOS ARM64 and Linux x64 commands")
    if args.experimental_windows_helper_launch and sys.platform != "win32":
        parser.error("--experimental-windows-helper-launch requires native Windows")
    if args.experimental_windows_runtime and (sys.platform != "win32" or args.target != "firefly"):
        parser.error("--experimental-windows-runtime requires native Windows --target firefly")
    if (
        args.target == "firefly"
        and sys.platform not in ["darwin", "linux"]
        and not (sys.platform == "win32" and args.experimental_windows_runtime)
    ):
        parser.error(
            "Desktop requires macOS/Linux or explicitly gated --experimental-windows-runtime"
        )
    if args.target == "firefly-window-probe" and sys.platform not in ["darwin", "linux", "win32"]:
        parser.error(
            "The native window probe is available only for macOS/Linux/experimental Windows"
        )
    if args.target in [
        "firefly-preload-probe",
        "firefly-byte-renderer-probe",
    ] and sys.platform not in ["darwin", "linux"]:
        parser.error("The owned sandboxed helper is available only for macOS/Linux probes")
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    upstream = prepare_ladybird(ROOT)
    vcpkg = ROOT / "build/vcpkg"
    toolchain = vcpkg / "scripts/buildsystems/vcpkg.cmake"
    if not toolchain.is_file():
        parser.error("Run python3 tooling/bootstrap.py first")
    manifest = json.loads((upstream / "vcpkg.json").read_text(encoding="utf-8"))
    baseline = manifest["builtin-baseline"]
    revision = subprocess.check_output(
        ["git", "-C", str(vcpkg), "rev-parse", "HEAD"], text=True
    ).strip()
    if revision != baseline:
        parser.error("vcpkg checkout does not match Ladybird baseline; run tooling/bootstrap.py")
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    cache = build / "CMakeCache.txt"
    if cache.exists():
        for line in cache.read_text(encoding="utf-8").splitlines():
            key = "CMAKE_HOME_DIRECTORY:INTERNAL="
            if (
                line.startswith(key)
                and Path(line.removeprefix(key)).resolve() != upstream.resolve()
            ):
                parser.error("Ladybird source or patch stack changed; use a fresh --build-dir")
    command = [
        "cmake",
        "-S",
        str(upstream),
        "-B",
        str(build),
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        f"-DCMAKE_PROJECT_INCLUDE_BEFORE={ROOT}/firefly/renderer/Dependencies.cmake",
        f"-DCMAKE_PROJECT_ladybird_INCLUDE={ROOT}/firefly/renderer/Inject.cmake",
        # CMake embeds the patch glob path verbatim in VerifyGlobs.cmake.
        f"-DFIREFLY_SOURCE_DIR={ROOT.as_posix()}",
        "-DFIREFLY_CHECK_LADYBIRD_PATCH_STACK=ON",
        f"-DLADYBIRD_CACHE_DIR={ROOT}/build/renderer-cache",
        "-DBUILD_TESTING=OFF",
        "-DENABLE_JS_JIT=OFF",
        f"-DLADYBIRD_ENABLE_LTO={'ON' if args.lto else 'OFF'}",
        "-DENABLE_INSTALL_HEADERS=OFF",
        "-DLADYBIRD_ENABLE_UPDATE_CHECK=OFF",
        "-DCMAKE_SKIP_INSTALL_RULES=ON",
    ]
    command.extend(cache_options)
    if sys.platform == "win32":
        dav1d_port = prepare_dav1d(vcpkg, build, manifest)
        command.extend(
            [
                "-DCMAKE_C_COMPILER=clang-cl",
                "-DCMAKE_CXX_COMPILER=clang-cl",
                f"-DVCPKG_OVERLAY_PORTS={dav1d_port or ''}",
            ]
        )
    elif sys.platform == "linux":
        codec_port = prepare_linux_ffmpeg(ROOT, build)
        command.append(f"-DVCPKG_OVERLAY_PORTS={codec_port}")
    command.append(
        f"-DFIREFLY_EXPERIMENTAL_WINDOWS_RUNTIME={'ON' if args.experimental_windows_runtime else 'OFF'}"
    )
    command.append(
        f"-DFIREFLY_EXPERIMENTAL_WINDOWS_HELPER_LAUNCH={'ON' if args.experimental_windows_helper_launch else 'OFF'}"
    )
    if args.target == "firefly":
        manifest = prepare(
            ROOT,
            build / "firefly-manifest",
            linux=sys.platform == "linux",
            windows=sys.platform == "win32",
        )
        command.extend([f"-DVCPKG_MANIFEST_DIR={manifest}", "-DFIREFLY_BUILD_RUNTIME=ON"])
    elif sys.platform == "linux":
        manifest = prepare_linux_renderer(ROOT, build / "renderer-manifest")
        command.extend([f"-DVCPKG_MANIFEST_DIR={manifest}", "-DFIREFLY_BUILD_RUNTIME=OFF"])
    else:
        command.extend([f"-DVCPKG_MANIFEST_DIR={upstream}", "-DFIREFLY_BUILD_RUNTIME=OFF"])
    # Linux's sandboxed RequestServer and LibCrypto must share the initialized provider.
    shared_openssl = args.shared_openssl or (sys.platform == "linux" and args.target == "firefly")
    command.append(f"-DFIREFLY_SHARED_OPENSSL={'ON' if shared_openssl else 'OFF'}")
    command.append(f"-DELYTRA_OPTIMIZE_SIZE={'ON' if args.optimize_size else 'OFF'}")
    command.append(f"-DLADYBIRD_BASELINE_CPU_TARGET={'ON' if args.baseline_cpu else 'OFF'}")
    environment = {**os.environ, "VCPKG_MAX_CONCURRENCY": str(args.jobs)}
    subprocess.run(command, cwd=ROOT, env=environment, check=True)
    if args.ccache:
        compiler_cache.check(build, args.target)
    if args.baseline_cpu:
        subprocess.run(
            [
                sys.executable,
                str(
                    ROOT
                    / "tooling"
                    / ("check_linux_cpu.py" if sys.platform == "linux" else "check_macos_cpu.py")
                ),
                "--build",
                str(build),
            ],
            cwd=ROOT,
            check=True,
        )
    if args.optimize_size:
        subprocess.run(
            [
                sys.executable,
                str(ROOT / "tooling/check_size_optimization.py"),
                "--build",
                str(build),
            ],
            cwd=ROOT,
            check=True,
        )
    if not args.configure_only:
        subprocess.run(
            ["cmake", "--build", str(build), "--target", args.target, "--parallel", str(args.jobs)],
            cwd=ROOT,
            check=True,
        )
    prepare_ladybird(ROOT, verify_source=upstream)


if __name__ == "__main__":
    main()
