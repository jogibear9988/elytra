# Ladybird trims converter data from the vcpkg ICU library. Mite needs the full tables for
# Node-compatible decoding. Select the same pinned port with only that trim removed, before vcpkg
# reads its overlay list.
function(elytra_use_full_icu_data ladybird)
    if(CMAKE_TOOLCHAIN_FILE MATCHES "vcpkg\\.cmake$")
        set(icu_upstream_port "${ladybird}/Meta/CMake/vcpkg/overlay-ports/icu")
        set(icu_overlay "${CMAKE_BINARY_DIR}/elytra-dependencies/icu")
        file(STRINGS "${icu_upstream_port}/portfile.cmake" icu_trim_line
             REGEX "^[ ]+remove-unused-data[.]patch ")
        list(LENGTH icu_trim_line icu_trim_count)
        if(NOT icu_trim_count EQUAL 1)
            message(FATAL_ERROR "Review the pinned ICU data trim before composing the Elytra port")
        endif()
        file(GLOB icu_port_files CONFIGURE_DEPENDS "${icu_upstream_port}/*")
        foreach(icu_port_file IN LISTS icu_port_files)
            get_filename_component(icu_port_name "${icu_port_file}" NAME)
            if(NOT icu_port_name STREQUAL "portfile.cmake")
                configure_file("${icu_port_file}" "${icu_overlay}/${icu_port_name}" COPYONLY)
            endif()
        endforeach()
        set_property(
            DIRECTORY
            APPEND
            PROPERTY CMAKE_CONFIGURE_DEPENDS "${icu_upstream_port}/portfile.cmake")
        file(READ "${icu_upstream_port}/portfile.cmake" icu_recipe)
        string(REPLACE "${icu_trim_line}\n" "" icu_full_recipe "${icu_recipe}")
        if(icu_recipe STREQUAL icu_full_recipe)
            message(FATAL_ERROR "Cannot remove the pinned ICU data trim")
        endif()
        file(WRITE "${icu_overlay}/portfile.cmake" "${icu_full_recipe}")
        list(PREPEND VCPKG_OVERLAY_PORTS "${icu_overlay}")
        list(REMOVE_DUPLICATES VCPKG_OVERLAY_PORTS)
        set(VCPKG_OVERLAY_PORTS
            "${VCPKG_OVERLAY_PORTS}"
            PARENT_SCOPE)
    endif()
endfunction()
