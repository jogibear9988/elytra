execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/check_renderer_hooks.py"
    RESULT_VARIABLE firefly_hook_check)
if(NOT firefly_hook_check EQUAL 0)
    message(FATAL_ERROR "Review the Firefly renderer entry adapters before updating")
endif()
add_custom_target(
    check-firefly-renderer-hooks
    COMMAND "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/check_renderer_hooks.py"
    VERBATIM)
# Keep each platform's resource discovery and sandbox implementation native. Linux acceptance is
# experimental until the dedicated hosted gate passes.
include("${CMAKE_CURRENT_LIST_DIR}/Layout.cmake")

# Use the executable name the pinned upstream launcher expects for WebContent.
get_target_property(firefly_renderer_output_name WebContent OUTPUT_NAME)
if(NOT firefly_renderer_output_name MATCHES "^[A-Za-z][A-Za-z0-9-]*$")
    message(FATAL_ERROR "Review the upstream renderer executable name")
endif()

# Replace the renderer with our producer and stage all other helpers under their executable names.
# The same generated inventory drives native packaging.
function(firefly_stage_unix_helpers target producer binary_directory resource_directory)
    add_custom_target(
        "${target}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${binary_directory}"
        COMMAND "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/stage_renderer_resources.py"
                --source "${firefly_resource_source}" --destination "${resource_directory}"
        DEPENDS "${producer}" ladybird ${ladybird_helper_processes}
        VERBATIM)
    set(inventory "")
    foreach(helper IN LISTS ladybird_helper_processes)
        if(helper STREQUAL "WebContent")
            set(helper_producer "${producer}")
        else()
            set(helper_producer "${helper}")
            add_custom_command(
                TARGET "${target}"
                POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E create_symlink "$<TARGET_FILE:${helper_producer}>"
                        "${binary_directory}/$<TARGET_FILE_NAME:${helper_producer}>"
                VERBATIM)
        endif()
        string(APPEND inventory "${helper}|$<TARGET_FILE_NAME:${helper_producer}>\n")
    endforeach()
    if(target STREQUAL "stage-firefly-runtime-helper")
        file(
            GENERATE
            OUTPUT "${CMAKE_BINARY_DIR}/firefly-runtime-helpers.txt"
            CONTENT "${inventory}")
    endif()
endfunction()
add_executable(
    FireflyWebContent
    "${CMAKE_CURRENT_LIST_DIR}/Entry.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/canvas/Session.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/autoplay/Session.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/permissions/Session.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/file-access/Session.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/web-request/Session.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/web-request/Startup.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/resources/Session.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/resources/Documents.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/UpstreamSessionAdapter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/DiagnosticSession.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/DiagnosticByteChannel.cpp"
    ${firefly_renderer_platform_sources})
include("${CMAKE_CURRENT_LIST_DIR}/title-bar/Targets.cmake")
add_dependencies(FireflyWebContent check-firefly-upstream check-firefly-renderer-hooks)
target_include_directories(FireflyWebContent PRIVATE "${FIREFLY_SOURCE_DIR}/firefly")
target_link_libraries(
    FireflyWebContent
    PRIVATE webcontentservice
            firefly-web-request-wire
            firefly-isolated-world
            LibSandbox
            LibURL
            firefly-byte-channel
            firefly-protocol-client
            firefly-renderer-process)
set_target_properties(
    FireflyWebContent PROPERTIES OUTPUT_NAME "${firefly_renderer_output_name}"
                                 RUNTIME_OUTPUT_DIRECTORY "${firefly_helper_binary_dir}")
ladybird_sign_helper_process(FireflyWebContent)
if(WIN32)
    set_target_properties(
        FireflyWebContent PROPERTIES OUTPUT_NAME FireflyWebContent RUNTIME_OUTPUT_DIRECTORY
                                                                   "${CMAKE_BINARY_DIR}/bin")
    target_link_libraries(FireflyWebContent PRIVATE firefly-windows-helper-launch)
    ladybird_windows_bin(FireflyWebContent CONSOLE)
endif()
ladybird_check_skia_confinement(FireflyWebContent)
if(WIN32)
    firefly_stage_windows_helper(stage-firefly-helper FireflyWebContent
                                 "${firefly_helper_binary_dir}")
else()
    firefly_stage_unix_helpers(stage-firefly-helper FireflyWebContent
                               "${firefly_helper_binary_dir}" "${firefly_helper_resources}")
endif()
add_executable(firefly-preload-probe "${FIREFLY_SOURCE_DIR}/firefly/renderer/main.cpp")
target_link_libraries(
    firefly-preload-probe
    PRIVATE LibWebView
            LibIPC
            LibURL
            LibGfx
            LibCore
            LibMain
            AK)
target_include_directories(firefly-preload-probe PRIVATE "${LADYBIRD_SOURCE_DIR}"
                                                         "${LADYBIRD_SOURCE_DIR}/Libraries")
target_compile_definitions(firefly-preload-probe
                           PRIVATE FIREFLY_LADYBIRD_DIRECTORY="${firefly_helper_binary_dir}")
add_dependencies(firefly-preload-probe stage-firefly-helper check-firefly-upstream)
ladybird_check_skia_confinement(firefly-preload-probe)
if(WIN32)
    target_link_libraries(firefly-preload-probe PRIVATE shell32)
    ladybird_windows_bin(firefly-preload-probe CONSOLE)
    add_custom_target(
        check-firefly-windows-renderer-startup
        COMMAND
            "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/tests/test_renderer_helper.py"
            --probe "$<TARGET_FILE:firefly-preload-probe>" --windows-helper
            "${firefly_helper_binary_dir}/ladybird-render.exe"
        DEPENDS firefly-preload-probe
        USES_TERMINAL VERBATIM)
endif()
add_executable(firefly-byte-renderer-probe
               "${FIREFLY_SOURCE_DIR}/firefly/renderer/ByteRendererProbe.cpp")
target_link_libraries(firefly-byte-renderer-probe PRIVATE LibWebView firefly-byte-channel LibURL
                                                          LibGfx LibMain)
target_compile_definitions(
    firefly-byte-renderer-probe PRIVATE FIREFLY_LADYBIRD_DIRECTORY="${firefly_helper_binary_dir}"
                                        FIREFLY_UPSTREAM_DIRECTORY="$<TARGET_FILE_DIR:ladybird>")
add_dependencies(firefly-byte-renderer-probe stage-firefly-helper check-firefly-upstream)
ladybird_check_skia_confinement(firefly-byte-renderer-probe)
add_custom_target(
    check-firefly-byte-renderer
    COMMAND "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/tests/test_byte_renderer.py"
            --probe "$<TARGET_FILE:firefly-byte-renderer-probe>"
    DEPENDS firefly-byte-renderer-probe
    USES_TERMINAL VERBATIM)
add_custom_target(
    check-firefly-renderer-helper
    COMMAND
        "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/tests/test_renderer_helper.py"
        --probe "$<TARGET_FILE:firefly-preload-probe>" --control
        "$<TARGET_FILE:firefly-renderer-probe>"
    DEPENDS firefly-preload-probe firefly-renderer-probe check-firefly-byte-renderer
    USES_TERMINAL VERBATIM)

if(FIREFLY_BUILD_RUNTIME)
    add_executable(
        FireflyRuntimeWebContent
        "${CMAKE_CURRENT_LIST_DIR}/Entry.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/canvas/Session.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/autoplay/Session.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/web-request/Session.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/web-request/Startup.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/permissions/Session.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/file-access/Session.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/resources/Session.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/resources/Documents.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/UpstreamSessionAdapter.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/PreloadSession.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/ipc/IpcEndpoint.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/ipc/IpcListeners.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/ipc/IpcChannel.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/ipc/ports/PortEndpoint.cpp"
        ${firefly_renderer_platform_sources})
    add_dependencies(FireflyRuntimeWebContent check-firefly-upstream check-firefly-renderer-hooks)
    target_include_directories(FireflyRuntimeWebContent PRIVATE "${CMAKE_CURRENT_LIST_DIR}"
                                                                "${FIREFLY_SOURCE_DIR}/firefly")
    target_link_libraries(
        FireflyRuntimeWebContent
        PRIVATE webcontentservice
                firefly-port-wire
                firefly-web-request-wire
                firefly-isolated-world
                LibSandbox
                LibURL
                firefly-protocol-client
                firefly-byte-channel
                firefly-renderer-process)
    set_target_properties(
        FireflyRuntimeWebContent
        PROPERTIES OUTPUT_NAME "${firefly_renderer_output_name}" RUNTIME_OUTPUT_DIRECTORY
                                                                 "${firefly_runtime_binary_dir}")
    ladybird_sign_helper_process(FireflyRuntimeWebContent)
    if(WIN32)
        set_target_properties(
            FireflyRuntimeWebContent PROPERTIES OUTPUT_NAME FireflyRuntimeWebContent
                                                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
        target_link_libraries(FireflyRuntimeWebContent PRIVATE firefly-windows-helper-launch)
        ladybird_windows_bin(FireflyRuntimeWebContent CONSOLE)
    endif()
    ladybird_check_skia_confinement(FireflyRuntimeWebContent)
    if(WIN32)
        firefly_stage_windows_helper(stage-firefly-runtime-helper FireflyRuntimeWebContent
                                     "${firefly_runtime_binary_dir}")
    else()
        firefly_stage_unix_helpers(stage-firefly-runtime-helper FireflyRuntimeWebContent
                                   "${firefly_runtime_binary_dir}" "${firefly_runtime_resources}")
    endif()
    add_dependencies(firefly stage-firefly-runtime-helper check-firefly-js)
    if(TARGET firefly-background-probe)
        add_dependencies(firefly-background-probe stage-firefly-runtime-helper check-firefly-js)
    endif()
    if(TARGET firefly-window-constraints-probe)
        add_dependencies(firefly-window-constraints-probe stage-firefly-runtime-helper
                         check-firefly-js)
    endif()
    if(TARGET firefly-title-bar-runtime-probe)
        add_dependencies(firefly-title-bar-runtime-probe stage-firefly-runtime-helper
                         check-firefly-js)
    endif()
    # A clean build of the test frontend needs the same runtime helper/resources.
    if(TARGET firefly-view-offscreen)
        add_dependencies(firefly-view-offscreen stage-firefly-runtime-helper check-firefly-js)
    endif()
    if(TARGET firefly-file-access-probe)
        add_dependencies(firefly-file-access-probe stage-firefly-runtime-helper check-firefly-js)
    endif()
    if(TARGET firefly-permission-boundary-probe)
        add_dependencies(firefly-permission-boundary-probe stage-firefly-runtime-helper
                         check-firefly-js)
    endif()
endif()

# Real parent/owned-child configuration before the helper's first page script.
add_executable(firefly-protocol-renderer-probe
               "${FIREFLY_SOURCE_DIR}/firefly/native/protocol/RendererProbe.cpp")
target_include_directories(firefly-protocol-renderer-probe PRIVATE "${FIREFLY_SOURCE_DIR}/firefly")
target_link_libraries(
    firefly-protocol-renderer-probe
    PRIVATE LibWebView
            LibIPC
            LibURL
            LibGfx
            LibCore
            LibMain
            AK)
target_compile_definitions(
    firefly-protocol-renderer-probe
    PRIVATE FIREFLY_PROTOCOL_DIAGNOSTIC_DIRECTORY="${firefly_helper_binary_dir}")
add_dependencies(firefly-protocol-renderer-probe stage-firefly-helper check-firefly-upstream)
if(FIREFLY_BUILD_RUNTIME)
    target_compile_definitions(
        firefly-protocol-renderer-probe
        PRIVATE FIREFLY_PROTOCOL_RUNTIME_DIRECTORY="${firefly_runtime_binary_dir}")
    add_dependencies(firefly-protocol-renderer-probe stage-firefly-runtime-helper)
    set(protocol_runtime_test_argument --runtime)
endif()
ladybird_check_skia_confinement(firefly-protocol-renderer-probe)
add_custom_target(
    check-firefly-protocol-renderer
    COMMAND "${Python3_EXECUTABLE}"
            "${FIREFLY_SOURCE_DIR}/tooling/tests/test_protocol_package_layout.py"
    COMMAND
        "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/tests/test_protocol_configuration.py"
        --probe "$<TARGET_FILE:firefly-protocol-renderer-probe>" --helper
        "$<TARGET_FILE:FireflyWebContent>" ${protocol_runtime_test_argument}
    DEPENDS firefly-protocol-renderer-probe check-firefly-rust-dom-origin-dependencies
    USES_TERMINAL VERBATIM)

# Preserve the explicit origin target name; all renderer policy acceptance is strict now.
add_custom_target(check-firefly-protocol-dom-origins DEPENDS check-firefly-protocol-renderer)

if(FIREFLY_BUILD_RUNTIME)
    add_executable(
        firefly-resource-renderer-probe
        "${FIREFLY_SOURCE_DIR}/firefly/renderer/ResourceRendererProbe.cpp"
        "${FIREFLY_SOURCE_DIR}/firefly/renderer/DocumentResources.cpp")
    target_link_libraries(
        firefly-resource-renderer-probe PRIVATE LibWebView firefly-protocol-file-server LibURL
                                                LibGfx LibCore LibMain)
    target_compile_definitions(
        firefly-resource-renderer-probe
        PRIVATE FIREFLY_RESOURCE_HELPER_DIRECTORY="${firefly_runtime_binary_dir}")
    add_dependencies(firefly-resource-renderer-probe stage-firefly-runtime-helper
                     check-firefly-upstream)
    ladybird_check_skia_confinement(firefly-resource-renderer-probe)
    add_custom_target(
        check-firefly-resource-renderer
        COMMAND
            "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/tests/test_resource_renderer.py"
            --probe "$<TARGET_FILE:firefly-resource-renderer-probe>"
        COMMAND
            "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/tests/test_document_resources.py"
            --probe "$<TARGET_FILE:firefly-resource-renderer-probe>"
        DEPENDS firefly-resource-renderer-probe
        VERBATIM)
endif()
