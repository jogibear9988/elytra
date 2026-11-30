include("${FIREFLY_SOURCE_DIR}/firefly/renderer/SourceAdapter.cmake")
set(fetch_sources
    "Libraries/LibFetch/Fetch/Fetching/Fetching.cpp"
    "Libraries/LibWeb/Fetch/Fetching/AgentFetching.cpp"
    "Libraries/LibWeb/Fetch/Fetching/FetchEventSink.cpp")
set(fetch_output "${CMAKE_BINARY_DIR}/firefly-adapters/fetch")
set(fetch_prepare "${FIREFLY_SOURCE_DIR}/tooling/prepare_fetch_transport.py")
set(fetch_args --upstream "${LADYBIRD_SOURCE_DIR}" --output "${fetch_output}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${fetch_prepare}" ${fetch_args}
                RESULT_VARIABLE fetch_check)
if(NOT fetch_check EQUAL 0)
    message(FATAL_ERROR "Review the owned protocol and request interception adapter")
endif()
foreach(original IN LISTS fetch_sources)
    get_filename_component(filename "${original}" NAME)
    if(original MATCHES "^Libraries/LibFetch/")
        set(fetch_owner LibFetch)
    else()
        set(fetch_owner LibWeb)
    endif()
    firefly_replace_source("${fetch_owner}" "${original}" "${fetch_output}/${filename}")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${LADYBIRD_SOURCE_DIR}/${original}")
endforeach()
set_property(
    DIRECTORY
    APPEND
    PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${fetch_prepare}"
             "${FIREFLY_SOURCE_DIR}/tooling/prepare_file_module_hook.py"
             "${LADYBIRD_SOURCE_DIR}/Services/WebContent/main.cpp"
             "${LADYBIRD_SOURCE_DIR}/Services/WebContent/Worker/WorkerThread.cpp")
target_sources(LibFetch PRIVATE "${CMAKE_CURRENT_LIST_DIR}/FileModules.cpp"
                                "${CMAKE_CURRENT_LIST_DIR}/FetchHooks.cpp")
add_custom_target(
    check-firefly-fetch-transport
    COMMAND "${Python3_EXECUTABLE}" "${fetch_prepare}" ${fetch_args}
    VERBATIM)
add_custom_target(check-firefly-file-module-hook)
add_dependencies(check-firefly-file-module-hook check-firefly-fetch-transport)
add_dependencies(LibFetch check-firefly-fetch-transport)
add_dependencies(LibWeb check-firefly-fetch-transport)
