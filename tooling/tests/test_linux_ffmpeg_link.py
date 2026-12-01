#!/usr/bin/env python3
"""Exercise the bundled codec build and relocated ELF loading with RTLD_LOCAL."""

import argparse
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tooling"))

from native_package import elf  # noqa: E402
from package_linux import bundled_codecs  # noqa: E402
from renderer_dependencies import prepare_linux_ffmpeg  # noqa: E402


def run_acceptance(executable, media, codecs, env):
    result = subprocess.run([executable], env=env)
    if result.returncode:
        # Distinguish a missing SONAME from this library's transitive imports and
        # report the actual linker tags even when the temporary tree is removed.
        for binary in [executable, media, *codecs]:
            subprocess.run(["readelf", "--dynamic", binary], check=True)
        result.check_returncode()


def check_sdk(build):
    for codec, symbol in zip(bundled_codecs(build), ("avcodec_version", "swresample_version")):
        dependencies = elf.dependencies(codec)
        utilities = [
            path for name, path in dependencies.items() if name.startswith("libavutil-ladybird.so.")
        ]
        assert len(utilities) == 1 and utilities[0].parent == codec.parent, dependencies
        library = ctypes.CDLL(str(codec), mode=os.RTLD_NOW | os.RTLD_LOCAL)
        version = getattr(library, symbol)
        version.argtypes = []
        version.restype = ctypes.c_uint
        assert version() > 0, f"Could not read runtime codec version: {codec.name}"
        print(f"PASS SDK codec {codec.name} and its SDK-local FFmpeg utility dependency")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, help="Load both actual codecs from the configured SDK")
    args = parser.parse_args()
    if sys.platform != "linux":
        raise SystemExit("This gate requires native Linux ELF tools")
    if args.sdk is not None:
        check_sdk(args.sdk)
        return
    with tempfile.TemporaryDirectory(prefix="firefly-ffmpeg-link-") as directory:
        source = Path(directory)
        port = prepare_linux_ffmpeg(ROOT, source)
        pinned = ROOT / "vendor/ladybird/Meta/CMake/vcpkg/overlay-ports/ffmpeg"
        recipe = (port / "portfile.cmake").read_bytes()
        assert b"vcpkg_check_linkage(ONLY_DYNAMIC_LIBRARY)" in recipe
        assert recipe.endswith((pinned / "portfile.cmake").read_bytes())

        (source / "dependency.c").write_text("int codec_dependency(void) { return 42; }\n")
        (source / "codec.c").write_text("""
extern int codec_dependency(void);
int codec_value(void) { return codec_dependency(); }
""")
        (source / "media.c").write_text(r"""
#include <dlfcn.h>
#include <stdio.h>

int media_accepts_codec(const char *soname, int (*is_private)(void))
{
    void *handle = dlopen(soname, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        fprintf(stderr, "Cannot open %s: %s\n", soname, dlerror());
        return 0;
    }
    int (*value)(void) = dlsym(handle, "codec_value");
    if (!value) {
        fprintf(stderr, "Missing codec symbol in %s: %s\n", soname, dlerror());
        dlclose(handle);
        return 0;
    }
    int decoded = value();
    int private_scope = is_private();
    if (decoded != 42 || !private_scope)
        fprintf(stderr, "%s resolved value %d; private scope %d\n", soname, decoded, private_scope);
    dlclose(handle);
    return decoded == 42 && private_scope;
}
""")
        (source / "main.c").write_text("""
#include <dlfcn.h>

int media_accepts_codec(const char *, int (*is_private)(void));

static int codec_is_private(void)
{
    return dlsym(RTLD_DEFAULT, "codec_value") == 0;
}

int main(void)
{
    int codec = media_accepts_codec("libavcodec-ladybird.so.1", codec_is_private);
    int resample = media_accepts_codec("libswresample-ladybird.so.1", codec_is_private);
    return !(codec && resample);
}
""")
        adapter = (ROOT / "firefly/renderer/LinuxFFmpeg.cmake").as_posix()
        (source / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.30)
project(BundledCodecVisibility LANGUAGES C)
add_library(avutil SHARED dependency.c)
set_target_properties(avutil PROPERTIES LIBRARY_OUTPUT_DIRECTORY sdk OUTPUT_NAME avutil-ladybird)
foreach(component IN ITEMS avcodec swresample)
    add_library(${{component}} SHARED codec.c)
    target_link_libraries(${{component}} PRIVATE avutil)
    set_target_properties(${{component}} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY sdk
        OUTPUT_NAME ${{component}}-ladybird
        SOVERSION 1
        BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "$ORIGIN"
    )
endforeach()
add_library(BundledFFmpeg::AVCODEC SHARED IMPORTED)
add_library(BundledFFmpeg::LIBSWRESAMPLE SHARED IMPORTED)
set_target_properties(BundledFFmpeg::AVCODEC PROPERTIES
    IMPORTED_LOCATION "${{CMAKE_BINARY_DIR}}/sdk/libavcodec-ladybird.so.1")
set_target_properties(BundledFFmpeg::LIBSWRESAMPLE PROPERTIES
    IMPORTED_LOCATION "${{CMAKE_BINARY_DIR}}/sdk/libswresample-ladybird.so.1")
add_library(media SHARED media.c)
target_link_libraries(media PRIVATE ${{CMAKE_DL_LIBS}})
include("{adapter}")
firefly_use_bundled_ffmpeg(media)
add_executable(acceptance main.c)
target_link_libraries(acceptance PRIVATE media ${{CMAKE_DL_LIBS}})
""")
        build = source / "build"
        subprocess.run(["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja"], check=True)
        subprocess.run(["cmake", "--build", str(build)], check=True)
        assets = [
            Path(path) for path in (build / "firefly-linux-codecs.txt").read_text().splitlines()
        ]
        # vcpkg assigns each native Linux shared codec its own $ORIGIN RUNPATH.
        for codec in assets:
            assert elf.command("patchelf", "--print-rpath", codec).strip() == "$ORIGIN"
        env = {key: value for key, value in os.environ.items() if not key.startswith("LD_")}
        run_acceptance(build / "acceptance", build / "libmedia.so", assets, env)
        assert not any("-ladybird.so" in name for name in elf.dependencies(build / "libmedia.so"))

        package = source / "package"
        package.mkdir()
        shutil.copy2(build / "acceptance", package / "acceptance")
        closure = elf.stage(
            package,
            {package / "acceptance": build / "acceptance"},
            runtime_libraries=assets,
        )
        assert {codec.name for codec in assets} <= closure["libraries"].keys()
        relocated = source / "relocated"
        package.rename(relocated)
        build.rename(source / "sdk-inaccessible")
        library_directory = relocated / "lib"
        run_acceptance(
            relocated / "acceptance",
            library_directory / "libmedia.so",
            [library_directory / codec.name for codec in assets],
            env,
        )
        print("PASS bundled codec SONAME loading, RTLD_LOCAL scope and relocated ELF closure")


if __name__ == "__main__":
    main()
