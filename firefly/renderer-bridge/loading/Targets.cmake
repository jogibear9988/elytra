include("${FIREFLY_SOURCE_DIR}/firefly/renderer/SourceAdapter.cmake")
set(file_module_source "Libraries/LibFetch/Fetch/Fetching/Fetching.cpp")
set(file_module_fetch "${CMAKE_BINARY_DIR}/firefly-adapters/LocalFileFetching.cpp")
set(file_module_prepare "${FIREFLY_SOURCE_DIR}/tooling/prepare_file_module_hook.py")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${file_module_prepare}" --output
                        "${file_module_fetch}" RESULT_VARIABLE file_module_check)
if(NOT file_module_check EQUAL 0)
    message(FATAL_ERROR "Review the owned file module loading adapter")
endif()
set_property(
    DIRECTORY
    APPEND
    PROPERTY CMAKE_CONFIGURE_DEPENDS "${file_module_prepare}"
             "${LADYBIRD_SOURCE_DIR}/${file_module_source}")
firefly_replace_source(LibFetch "${file_module_source}" "${file_module_fetch}")
target_sources(LibFetch PRIVATE "${CMAKE_CURRENT_LIST_DIR}/FileModules.cpp")
add_custom_target(
    check-firefly-file-module-hook
    COMMAND "${Python3_EXECUTABLE}" "${file_module_prepare}" --output "${file_module_fetch}"
    VERBATIM)
add_dependencies(LibFetch check-firefly-file-module-hook)

# Keep the protocol and interception build gate until their response transport is ported.
set(fetch_transport_source "Libraries/LibWeb/Fetch/Fetching/Fetching.cpp")
set(fetch_transport "${CMAKE_BINARY_DIR}/firefly-adapters/FetchTransport.cpp")
set(fetch_transport_prepare "${FIREFLY_SOURCE_DIR}/tooling/prepare_fetch_transport.py")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${fetch_transport_prepare}" --output
                        "${fetch_transport}" RESULT_VARIABLE fetch_transport_check)
if(NOT fetch_transport_check EQUAL 0)
    message(FATAL_ERROR "Review the owned protocol and request interception adapter")
endif()
set_property(
    DIRECTORY
    APPEND
    PROPERTY CMAKE_CONFIGURE_DEPENDS "${fetch_transport_prepare}"
             "${LADYBIRD_SOURCE_DIR}/${fetch_transport_source}")
firefly_replace_source(LibWeb "${fetch_transport_source}" "${fetch_transport}")
set_property(
    SOURCE "${fetch_transport}" TARGET_DIRECTORY LibWeb
    APPEND
    PROPERTY INCLUDE_DIRECTORIES "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge")
add_custom_target(
    check-firefly-fetch-transport
    COMMAND "${Python3_EXECUTABLE}" "${fetch_transport_prepare}" --output "${fetch_transport}"
    VERBATIM)
add_dependencies(LibWeb check-firefly-fetch-transport)
