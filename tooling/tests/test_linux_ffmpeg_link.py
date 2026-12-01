#!/usr/bin/env python3
"""Exercise the bundled codec build and relocated ELF loading with RTLD_LOCAL."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tooling"))

from native_package import elf  # noqa: E402
from renderer_dependencies import prepare_linux_ffmpeg  # noqa: E402


def main():
    if sys.platform != "linux":
        raise SystemExit("This gate requires native Linux ELF tools")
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
        (source / "media.c").write_text("""
#include <dlfcn.h>

int media_accepts_codec(const char *soname)
{
    void *handle = dlopen(soname, RTLD_NOW | RTLD_LOCAL);
    if (!handle)
        return 0;
    int (*value)(void) = dlsym(handle, "codec_value");
    int accepted = value && value() == 42 && !dlsym(RTLD_DEFAULT, "codec_value");
    dlclose(handle);
    return accepted;
}
""")
        (source / "main.c").write_text("""
int media_accepts_codec(const char *);
int main(void)
{
    return !(media_accepts_codec("libavcodec-ladybird.so.1")
        && media_accepts_codec("libswresample-ladybird.so.1"));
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
        SKIP_BUILD_RPATH TRUE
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
target_link_libraries(acceptance PRIVATE media)
""")
        build = source / "build"
        subprocess.run(["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja"], check=True)
        subprocess.run(["cmake", "--build", str(build)], check=True)
        env = {key: value for key, value in os.environ.items() if not key.startswith("LD_")}
        subprocess.run([build / "acceptance"], check=True, env=env)
        assert not any("-ladybird.so" in name for name in elf.dependencies(build / "libmedia.so"))

        package = source / "package"
        package.mkdir()
        assets = [
            Path(path) for path in (build / "firefly-linux-codecs.txt").read_text().splitlines()
        ]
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
        subprocess.run([relocated / "acceptance"], check=True, env=env)
        print("PASS bundled codec SONAME loading, RTLD_LOCAL scope and relocated ELF closure")


if __name__ == "__main__":
    main()
