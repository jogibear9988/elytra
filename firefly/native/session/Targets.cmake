# Compare actual session identity when native browser events cross process boundaries.
include("${FIREFLY_SOURCE_DIR}/firefly/renderer/SourceAdapter.cmake")
set(partition_output "${CMAKE_BINARY_DIR}/firefly-adapters/partitions")
set(partition_script "${FIREFLY_SOURCE_DIR}/tooling/prepare_partition_boundaries.py")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${partition_script}" --output "${partition_output}"
                RESULT_VARIABLE partition_status)
if(NOT partition_status EQUAL 0)
    message(FATAL_ERROR "Review the pinned native session boundaries")
endif()
foreach(source CookieJar.cpp WorkerAgentManager.cpp NotificationManager.cpp)
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${LADYBIRD_SOURCE_DIR}/Libraries/LibWebView/${source}")
    firefly_replace_source(LibWebView "Libraries/LibWebView/${source}"
                           "${partition_output}/${source}")
endforeach()
set_property(
    DIRECTORY
    APPEND
    PROPERTY CMAKE_CONFIGURE_DEPENDS "${partition_script}")
add_custom_target(
    check-firefly-session-boundaries
    COMMAND "${Python3_EXECUTABLE}" "${partition_script}" --output "${partition_output}"
    VERBATIM)
target_sources(LibWebView PRIVATE "${CMAKE_CURRENT_LIST_DIR}/Selection.cpp")
add_dependencies(LibWebView check-firefly-session-boundaries)
