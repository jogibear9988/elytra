# Upstream dlopens the bundled FFmpeg by SONAME with RTLD_LOCAL. Include the SDK codec directory
# here without linking the codecs into the global scope.
function(firefly_use_bundled_ffmpeg target)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        return()
    endif()

    set(codec_inventory "")
    foreach(component IN ITEMS AVCODEC LIBSWRESAMPLE)
        get_target_property(codec BundledFFmpeg::${component} IMPORTED_LOCATION)
        if(NOT IS_ABSOLUTE "${codec}")
            message(FATAL_ERROR "Missing pinned shared FFmpeg component: ${component}")
        endif()
        cmake_path(GET codec PARENT_PATH codec_directory)
        list(APPEND codec_directories "${codec_directory}")
        string(APPEND codec_inventory "${codec}\n")
    endforeach()
    list(REMOVE_DUPLICATES codec_directories)
    set_property(
        TARGET ${target}
        APPEND
        PROPERTY BUILD_RPATH "${codec_directories}")
    # DT_RPATH also covers the codecs' indirect build-tree dependencies. The packager assigns each
    # staged DSO its own relative DT_RUNPATH.
    target_link_options(${target} PRIVATE "LINKER:--disable-new-dtags")
    file(
        GENERATE
        OUTPUT "${CMAKE_BINARY_DIR}/firefly-linux-codecs.txt"
        CONTENT "${codec_inventory}")
endfunction()
