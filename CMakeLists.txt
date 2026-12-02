cmake_minimum_required(VERSION 3.30)

# Reuse upstream library targets without configuring the browser dependency graph.
set(LADYBIRD_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor/ladybird")
if(NOT EXISTS "${LADYBIRD_SOURCE_DIR}/Libraries/LibJS/CMakeLists.txt")
    message(FATAL_ERROR "Initialize Ladybird: git submodule update --init --recursive")
endif()
include(mite/cmake/IcuData.cmake)
elytra_use_full_icu_data("${LADYBIRD_SOURCE_DIR}")
project(
    mite
    VERSION 0.1.0
    LANGUAGES C CXX)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/check_upstream.py"
    RESULT_VARIABLE upstream_check_result
    OUTPUT_VARIABLE upstream_check_output
    ERROR_VARIABLE upstream_check_error)
if(NOT upstream_check_result EQUAL 0)
    message(FATAL_ERROR "${upstream_check_output}${upstream_check_error}")
endif()
add_custom_target(
    check-ladybird
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/check_upstream.py"
    VERBATIM)
list(APPEND CMAKE_MODULE_PATH "${LADYBIRD_SOURCE_DIR}/Meta/CMake")
set(BUILD_SHARED_LIBS
    OFF
    CACHE BOOL "Build shared upstream libraries")
set(ENABLE_GUI_TARGETS OFF)
set(ENABLE_INSTALL_HEADERS OFF)
set(ENABLE_JS_JIT
    OFF
    CACHE BOOL "Enable upstream LibJS JIT")
set(LADYBIRD_ENABLE_LTO
    OFF
    CACHE BOOL "Enable C++ link-time optimization")
option(LADYBIRD_BASELINE_CPU_TARGET "Use upstream's common CPU baseline for distribution builds"
       OFF)
option(LADYBIRD_ENABLE_CCACHE "Cache C/C++ compilation with ccache" OFF)
if(LADYBIRD_ENABLE_CCACHE)
    include(setup_ccache)
endif()
set(LADYBIRD_VERSION "")
set(LADYBIRD_BROWSER_VERSION "${PROJECT_VERSION}")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(APPLE)
    enable_language(OBJCXX)
endif()
include(compile_options)
if(LADYBIRD_ENABLE_LTO AND NOT CMAKE_INTERPROCEDURAL_OPTIMIZATION)
    message(FATAL_ERROR "Requested LTO is unsupported by this compiler/linker")
endif()
include(lagom_install_options)
include(rust_crate)
include(mite/cmake/RustNoJit.cmake)
include(targets)
add_library(JSClangPlugin INTERFACE)
add_library(GenericClangPlugin INTERFACE)
add_lagom_library_install_rules(JSClangPlugin)
add_lagom_library_install_rules(GenericClangPlugin)

find_package(libuv CONFIG REQUIRED)
find_package(llhttp CONFIG REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(FastFloat CONFIG REQUIRED)
find_package(simdutf CONFIG REQUIRED)
find_package(zmij CONFIG REQUIRED)
find_package(mimalloc CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(ICU 78.3 EXACT REQUIRED COMPONENTS data i18n uc)
find_path(LLVM_LIBC_INCLUDE_DIR NAMES llvm-libc/shared/math.h REQUIRED)
pkg_check_modules(LIBPSL REQUIRED IMPORTED_TARGET libpsl)
if(WIN32)
    find_package(pthread REQUIRED)
    find_package(mman REQUIRED)
endif()
include_directories("${LADYBIRD_SOURCE_DIR}" "${LADYBIRD_SOURCE_DIR}/Libraries"
                    "${CMAKE_BINARY_DIR}" "${CMAKE_BINARY_DIR}/Libraries")
add_subdirectory("${LADYBIRD_SOURCE_DIR}/AK" AK)
foreach(
    library
    LibCore
    LibCrypto
    LibGC
    LibJS
    LibRegex
    LibSyntax
    LibTextCodec
    LibThreading
    LibUnicode
    LibURL)
    add_subdirectory("${LADYBIRD_SOURCE_DIR}/Libraries/${library}" "Libraries/${library}")
endforeach()

# Public LibJS realm/context headers expose GC::Heap, whose public threading dependency supplies
# pthread headers on Windows. The static upstream LibJS target keeps GC private; propagate that
# header contract for our standalone embedding consumers as the upstream shared-build interface
# already does.
target_link_libraries(LibJSStandalone INTERFACE LibGC)

include(mite/cmake/RustAggregate.cmake)
mite_aggregate_rust()
include(mite/cmake/ExecutionContextAdapter.cmake)
mite_adapt_execution_context("${CMAKE_SOURCE_DIR}")
target_sources(LibJSObjects PRIVATE mite/runtime/adapters/ModuleGraph.cpp)

include(mite/cmake/Runtime.cmake)
mite_add_runtime(mite-runtime "${CMAKE_SOURCE_DIR}" LibJSStandalone)
add_executable(mite mite/cli/main.cpp)
target_link_libraries(mite PRIVATE mite-runtime)
include(CTest)
if(BUILD_TESTING)
    # Compile real SDK/libuv types in every supported include order. Windows assertions check
    # Winsock layouts/signatures; these fixtures make no OS calls.
    foreach(order RANGE 0 2)
        add_library(mite-uv-headers-${order} OBJECT mite/tests/platform/UVHeaders.cpp)
        target_link_libraries(mite-uv-headers-${order} PRIVATE mite-runtime)
        target_compile_definitions(mite-uv-headers-${order} PRIVATE MITE_UV_HEADER_ORDER=${order})
        add_dependencies(mite mite-uv-headers-${order})
    endforeach()
    # OpenSSL's public ssl.h also imports Winsock. Keep real SDK header-order coverage independent
    # of which runtime source happens to compile first.
    foreach(order RANGE 0 5)
        add_library(mite-openssl-headers-${order} OBJECT mite/tests/platform/SSLHeaders.cpp)
        target_link_libraries(mite-openssl-headers-${order} PRIVATE mite-runtime)
        target_compile_definitions(mite-openssl-headers-${order}
                                   PRIVATE MITE_SSL_HEADER_ORDER=${order})
        add_dependencies(mite mite-openssl-headers-${order})
    endforeach()
    add_test(NAME mite-uv-header-boundary COMMAND "${Python3_EXECUTABLE}"
                                                  "${CMAKE_SOURCE_DIR}/tooling/check_uv_headers.py")
    add_test(NAME mite-uv-header-guard
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_uv_headers.py")
    add_executable(firefly-startup-probe firefly/native/platform/StartupProbe.cpp)
    add_dependencies(mite firefly-startup-probe)
    add_test(NAME firefly-startup-options COMMAND "$<TARGET_FILE:firefly-startup-probe>")
    if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME firefly-launcher-options
                 COMMAND "${Python3_EXECUTABLE}"
                         "${CMAKE_SOURCE_DIR}/tooling/tests/test_launcher_options.py")
    endif()
    add_executable(mite-execution-context-probe mite/tests/embedding/ExecutionContext.cpp)
    target_link_libraries(mite-execution-context-probe PRIVATE LibJSStandalone)
    add_dependencies(mite mite-execution-context-probe)
    add_test(NAME mite-execution-context COMMAND "$<TARGET_FILE:mite-execution-context-probe>")
    add_test(NAME mite-rust-lock COMMAND "${Python3_EXECUTABLE}"
                                         "${CMAKE_SOURCE_DIR}/tooling/check_mite_rust_lock.py")
    add_test(NAME mite-rust-lock-guard
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_mite_rust_lock.py")
    add_test(NAME firefly-hub-lifecycle-guard
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_hub_lifecycle.py")
    add_test(NAME firefly-hub-connection-guard
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_hub_connection.py")
    add_test(NAME firefly-x11-manager-ordering
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_x11_manager.py")
    add_test(NAME firefly-designer-shell
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_designer_shell.py")
    add_test(NAME firefly-hub-frontend-headers
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_hub_frontend_headers.py")
    add_test(NAME firefly-hub-header-policy
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_hub_header_policy.py")
    add_test(NAME firefly-canvas-file-adapters
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_canvas_file_adapters.py")
    add_test(NAME firefly-timer-map-adapter
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_timer_map_adapter.py")
    add_executable(mite-embedded-host mite/tests/embedding/Host.cpp)
    target_link_libraries(mite-embedded-host PRIVATE mite-runtime)
    # The documented build target must produce every enabled CTest fixture.
    add_dependencies(mite mite-embedded-host)
    if(WIN32)
        add_executable(
            firefly-code-oss-device-id-host
            firefly/tests/code-oss/WindowsDeviceIdHost.cpp
            firefly/compat/code-oss/device-id/WindowsHost.cpp
            firefly/compat/code-oss/device-id/WindowsRegistry.cpp)
        target_link_libraries(firefly-code-oss-device-id-host PRIVATE mite-runtime advapi32)
        add_dependencies(mite firefly-code-oss-device-id-host)
        add_test(
            NAME firefly-code-oss-windows-device-id
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_windows_deviceid.py" --probe
                "$<TARGET_FILE:firefly-code-oss-device-id-host>")
    endif()
    add_executable(mite-policy-host-probe mite/tests/policy-watcher/HostProbe.cpp)
    target_link_libraries(mite-policy-host-probe PRIVATE mite-runtime)
    add_dependencies(mite mite-policy-host-probe)
    add_test(
        NAME mite-policy-host
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_policy_watcher_host.py"
            --probe "$<TARGET_FILE:mite-policy-host-probe>")
    if(APPLE)
        add_executable(mite-policy-provider-probe mite/tests/policy-watcher/ProviderProbe.cpp
                                                  mite/runtime/platform/policy/ProviderMac.cpp)
        target_include_directories(mite-policy-provider-probe
                                   PRIVATE "${CMAKE_SOURCE_DIR}/mite/runtime")
        target_compile_definitions(mite-policy-provider-probe
                                   PRIVATE MITE_POLICY_PROVIDER_TESTING=1)
        target_link_libraries(mite-policy-provider-probe PRIVATE AK "-framework CoreFoundation"
                                                                 "-framework CoreServices")
        add_dependencies(mite mite-policy-provider-probe)
        add_test(NAME mite-policy-provider COMMAND "$<TARGET_FILE:mite-policy-provider-probe>")
        add_test(NAME mite-policy-provider-read-only
                 COMMAND "$<TARGET_FILE:mite-policy-provider-probe>" --read-only)
    endif()
    if(WIN32)
        add_executable(mite-startup-probe mite/tests/embedding/WindowsStartup.cpp)
        target_link_libraries(mite-startup-probe PRIVATE mite-runtime Dbghelp)
        add_dependencies(mite mite-startup-probe)
    endif()
    add_test(
        NAME mite-host-modules
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_host_modules.py"
                --host "$<TARGET_FILE:mite-embedded-host>" --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-embedding
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_embedding.py"
                     --host "$<TARGET_FILE:mite-embedded-host>" --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-runtime-js COMMAND "${Python3_EXECUTABLE}"
                                          "${CMAKE_SOURCE_DIR}/tooling/check_runtime_js.py")
    add_test(NAME firefly-renderer-platforms
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_renderer_platforms.py")
    add_test(NAME firefly-release-artifacts
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_release_artifacts.py")
    add_test(NAME firefly-code-oss-sample-source
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_sample.py")
    # These reproduce source/transaction and refusal contracts, not native Windows execution.
    foreach(component desktop_policy helper_source broker_source sandbox_evidence
                      network_evidence_source)
        add_test(NAME firefly-windows-${component}
                 COMMAND "${Python3_EXECUTABLE}"
                         "${CMAKE_SOURCE_DIR}/tooling/tests/test_windows_${component}.py")
    endforeach()
    add_test(NAME mite-upstream COMMAND "${Python3_EXECUTABLE}"
                                        "${CMAKE_SOURCE_DIR}/tooling/check_upstream.py")
    add_test(NAME mite-upstream-guard COMMAND "${Python3_EXECUTABLE}"
                                              "${CMAKE_SOURCE_DIR}/tooling/tests/test_upstream.py")
    add_test(NAME mite-behavior
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_runtime.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-modules
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_modules.py"
                     --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-module-utilities
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_module_utilities.py"
            --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-module-paths
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_module_paths.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-util-inherits
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_inherits.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-util-promisify
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_promisify.py"
                     --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-module-hooks
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_module_hooks.py"
                --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-commonjs-interception
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_commonjs_interception.py" --mite
            "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    set_tests_properties(mite-commonjs-interception PROPERTIES TIMEOUT 120 LABELS
                                                               "runtime;modules;gc")
    add_test(
        NAME mite-host-filesystem
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_original_fs.py"
                --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(NAME mite-commonjs
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_commonjs.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-cjs-namespaces
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_cjs_namespaces.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-child-process
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_child_process.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-process-exit
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_process_exit.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-fork
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_fork.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-deprecate
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_deprecate.py"
                     --mite "$<TARGET_FILE:mite>")
    set_tests_properties(mite-deprecate PROPERTIES TIMEOUT 50 LABELS "runtime;native")
    if(NOT WIN32)
        add_test(NAME mite-pty
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_pty.py"
                         --mite "$<TARGET_FILE:mite>")
        set_tests_properties(mite-pty PROPERTIES TIMEOUT 120 LABELS "runtime;pty")
    endif()
    add_test(NAME mite-tty
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_tty.py" --mite
                     "$<TARGET_FILE:mite>")
    set_tests_properties(mite-tty PROPERTIES TIMEOUT 50 LABELS "runtime;native")
    add_test(
        NAME mite-worker-threads
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_worker_threads.py"
                --mite "$<TARGET_FILE:mite>")
    set_tests_properties(mite-worker-threads PROPERTIES TIMEOUT 90 LABELS "runtime;native")
    add_test(
        NAME mite-stat-watcher
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_stat_watcher.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-stat-watcher-gc
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_stat_watcher_gc.py"
                --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(NAME mite-realpath
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_realpath.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-event-watcher
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_event_watcher.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-code-oss-spdlog
             COMMAND "$<TARGET_FILE:mite>"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_spdlog.mjs")
    add_test(
        NAME mite-event-watcher-lifetime
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_event_watcher_lifetime.py" --mite
            "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-cjs-namespace-gc
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_cjs_namespace_gc.py"
            --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-cjs-lexer-policy
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_cjs_lexer_policy.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-cjs-reentry
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_cjs_reentry.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-desktop-capture-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_desktop_capture_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-notification-policy
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_notification_policy.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-power-monitor-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_power_monitor_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-power-save-blocker-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_power_save_blocker_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-shell-policy
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_shell_policy.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-system-preferences-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_system_preferences_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(NAME mite-exec-file
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_exec_file.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-protocol-responses
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_protocol_responses.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-modern-protocol-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_modern_protocol_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-compositor-cpu-argv
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_gpu_cpu_policy.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME firefly-gpu-policy
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_gpu_policy.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-policy-watcher-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_policy_watcher_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(NAME mite-policy-watcher-adapter
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_policy_watcher_adapter.py")
    add_test(
        NAME mite-policy-watcher-public
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_policy_watcher_public.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-frames-policy
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_frames_policy.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-background-color-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_background_color_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-web-request-policy
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_web_request_policy.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-session-permissions-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_session_permissions_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-dialog-policy
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_dialog_policy.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-window-constraints-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_window_constraints_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-window-input-policy
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_window_input_policy.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-global-shortcut-policy
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_global_shortcut_policy.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-net-policy
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_firefly_net_policy.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-exec
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_exec.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-url-legacy
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_url_legacy.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-web-crypto
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_web_crypto.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-exec-gc
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_exec_gc.py"
                     --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(NAME mite-packages
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_packages.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-builtins
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_builtins.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-lifetime
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_lifetime.py"
                     --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(NAME mite-abort
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_abort.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-process-timing
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_process_timing.py"
                --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-process-stdio
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_process_stdio.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-title-bar-policy
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_title_bar_policy.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-perf-hooks
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_perf_hooks.py"
                     --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-process-events
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_process_events.py"
                --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-process-kill
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_process_kill.py"
                --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    set_tests_properties(mite-process-kill PROPERTIES TIMEOUT 120 LABELS "runtime;process")
    add_test(
        NAME mite-process-errors
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_process_errors.py"
                --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(NAME mite-assert
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_assert.py"
                     --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(NAME mite-readline
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_readline.py"
                     --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-code-oss-os-release
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_os_release.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-code-oss-bootstrap
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_bootstrap.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-code-oss-platform
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_platform.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-code-oss-cache
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_cache.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME code-oss-probe-profile
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_probe_profile.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-error-stack
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_error_stack.py"
                --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-code-oss-engine
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_engine.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-code-oss-local-desktop
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_local_desktop.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-code-oss-pty-host-debug
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_pty_host_debug.py" --mite
            "$<TARGET_FILE:mite>")
    set_tests_properties(mite-code-oss-pty-host-debug PROPERTIES TIMEOUT 120 LABELS
                                                                 "runtime;code-oss")
    add_test(
        NAME mite-code-oss-window-preferences
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_window_preferences.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-spellcheck-policy
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_spellcheck_policy.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-code-oss-nls
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_nls.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-code-oss-dependencies
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_code_oss_dependencies.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-zoom-policy
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_zoom_policy.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME firefly-view-preferences-source
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_view_preferences.py")
    add_test(
        NAME firefly-view-policy
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_view_policy.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME firefly-screen-policy
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_screen.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME firefly-clipboard-policy
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_clipboard.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME firefly-theme-policy
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_theme.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-window-geometry-policy
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_window_geometry.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-web-streams
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_web_streams.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME firefly-rust-origin-driver
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/rust-origin/test_driver.py"
                --compiler "${CMAKE_CXX_COMPILER}")
    add_test(NAME firefly-protocol-origin-adapter
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/prepare_protocol_origin_hooks.py")
    add_test(
        NAME mite-web-adapters
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_web_adapters.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-fetch
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_fetch.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-fetch-data
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_fetch_data.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-zlib
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_zlib.py"
                     --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(
        NAME mite-compression
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_compression.py"
                --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(NAME mite-runtime-line-endings
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_runtime_line_endings.py")
    add_test(NAME mite-runtime-notices
             COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_SOURCE_DIR}/tooling/tests/test_runtime_notices.py")
    add_test(NAME mite-immediates
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_immediates.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-ticks
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_ticks.py"
                     --mite "$<TARGET_FILE:mite>")
    add_executable(mite-os-netmask-probe mite/tests/os/netmask.cpp)
    target_include_directories(mite-os-netmask-probe PRIVATE "${CMAKE_SOURCE_DIR}/mite/runtime")
    add_dependencies(mite mite-os-netmask-probe)
    add_test(NAME mite-os-netmask COMMAND "$<TARGET_FILE:mite-os-netmask-probe>")
    add_test(
        NAME mite-crypto-hmac
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_crypto_hmac.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-crypto-hash
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_crypto_hash.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-crypto-random
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_crypto_random.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-crypto-random-int
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_crypto_random_int.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-expose-gc
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_expose_gc.py"
                     --mite "$<TARGET_FILE:mite>")
    set_tests_properties(mite-expose-gc PROPERTIES TIMEOUT 120 LABELS "runtime;gc")
    add_test(
        NAME mite-data-modules
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_data_modules.py"
                --mite "$<TARGET_FILE:mite>")
    set_tests_properties(mite-data-modules PROPERTIES TIMEOUT 120 LABELS "runtime;modules")
    add_test(
        NAME mite-http-client
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_http_client.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-http-upgrade
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_http_upgrade.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-crypto-byte-primitives
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_crypto_byte_primitives.py" --mite
            "$<TARGET_FILE:mite>")
    add_test(NAME mite-websocket
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_websocket.py"
                     --mite "$<TARGET_FILE:mite>")
    set_tests_properties(mite-http-upgrade mite-crypto-byte-primitives PROPERTIES TIMEOUT 60 LABELS
                                                                                  "runtime;network")
    set_tests_properties(mite-websocket PROPERTIES TIMEOUT 90 LABELS "runtime;network")
    add_test(NAME mite-http-agent
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_http_agent.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-process-title
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_process_title.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-structured-clone
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_structured_clone.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-os-constants
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_os_constants.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-os-priority
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_os_priority.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-os-network
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_os_network.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-os-data
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_os_data.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-os
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_os.py" --mite
                     "$<TARGET_FILE:mite>")
    add_test(NAME mite-http
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_http.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-http-external
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_http_external.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-http-headers
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_http_headers.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-dns
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_dns.py" --mite
                     "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-dns-validation
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_dns_validation.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-net-abort
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tooling/tests/test_net_abort.py"
            --mite $<TARGET_FILE:mite>)
    add_test(NAME mite-http-abort
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_http_abort.py"
                     --mite $<TARGET_FILE:mite>)
    add_test(NAME mite-tls
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_tls.py" --mite
                     $<TARGET_FILE:mite> --host $<TARGET_FILE:mite-embedded-host>)
    add_test(NAME mite-https
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_https.py"
                     --mite $<TARGET_FILE:mite> --host $<TARGET_FILE:mite-embedded-host>)
    add_test(NAME mite-net
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_net.py" --mite
                     "$<TARGET_FILE:mite>")
    add_test(NAME mite-net-pipes
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_net_pipes.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-net-addresses
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_net_addresses.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-stream-writable-admission
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_stream_writable.py"
                --mite "$<TARGET_FILE:mite>" --host "$<TARGET_FILE:mite-embedded-host>")
    add_test(NAME mite-streams
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_streams.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-string-decoder
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_string_decoder.py"
                --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-encoding
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_encoding.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-url
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_url.py" --mite
                     "$<TARGET_FILE:mite>")
    add_test(NAME mite-url-paths
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_url_paths.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-filesystem
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_fs.py" --mite
                     "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-file-write-stream
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_file_write_stream.py"
            --mite "$<TARGET_FILE:mite>")
    add_test(
        NAME mite-file-write-stream-gc
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tooling/tests/test_file_write_stream_gc.py" --host
            "$<TARGET_FILE:mite-embedded-host>")
    add_test(NAME mite-buffer
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_buffer.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-path
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_path.py"
                     --mite "$<TARGET_FILE:mite>")
    add_test(NAME mite-npm
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tooling/tests/test_npm.py" --mite
                     "$<TARGET_FILE:mite>")
endif()
include(mite/cmake/SizeOptimization.cmake)
elytra_enable_size_optimization()
install(TARGETS mite RUNTIME DESTINATION bin)
if(LADYBIRD_ICU_DATA_FILE)
    # The pinned loader resolves this relative to the installed executable.
    install(FILES "${LADYBIRD_ICU_DATA_FILE}" DESTINATION share/Lagom/icu)
endif()
