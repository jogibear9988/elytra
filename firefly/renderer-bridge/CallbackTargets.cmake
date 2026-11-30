execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/check_renderer_hooks.py"
    RESULT_VARIABLE firefly_callback_check)
if(NOT firefly_callback_check EQUAL 0)
    message(FATAL_ERROR "Review the owned WebIDL callback adapter")
endif()
get_target_property(firefly_web_sources LibWeb SOURCES)
get_target_property(firefly_web_source_dir LibWeb SOURCE_DIR)
get_target_property(firefly_web_binary_dir LibWeb BINARY_DIR)
set(firefly_callback_source_count 0)
set(firefly_timer_source_count 0)
set(firefly_observer_source_count 0)
set(firefly_listener_source_count 0)
set(firefly_filter_source_count 0)
set(firefly_iterator_binding_count 0)
set(firefly_walker_binding_count 0)
set(firefly_web_adapted_sources)
foreach(source IN LISTS firefly_web_sources)
    if(source STREQUAL "WebIDL/AbstractOperations.cpp"
       OR source STREQUAL "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/WebIDL/AbstractOperations.cpp")
        math(EXPR firefly_callback_source_count "${firefly_callback_source_count}+1")
        list(APPEND firefly_web_adapted_sources
             "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/CallbackAdapter.cpp")
    elseif(source STREQUAL "HTML/WindowOrWorkerGlobalScope.cpp"
           OR source STREQUAL
              "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/HTML/WindowOrWorkerGlobalScope.cpp")
        math(EXPR firefly_timer_source_count "${firefly_timer_source_count}+1")
        list(APPEND firefly_web_adapted_sources
             "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/timers/TimerMapAdapter.cpp")
    elseif(source STREQUAL "DOM/MutationObserver.cpp"
           OR source STREQUAL "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/DOM/MutationObserver.cpp")
        math(EXPR firefly_observer_source_count "${firefly_observer_source_count}+1")
        list(
            APPEND firefly_web_adapted_sources
            "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/observers/ObserverAdapter.cpp")
    elseif(source STREQUAL "DOM/EventTarget.cpp"
           OR source STREQUAL "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/DOM/EventTarget.cpp")
        math(EXPR firefly_listener_source_count "${firefly_listener_source_count}+1")
        list(APPEND firefly_web_adapted_sources
             "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/events/ListenerAdapter.cpp")
    elseif(source STREQUAL "DOM/NodeFilter.cpp"
           OR source STREQUAL "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/DOM/NodeFilter.cpp")
        math(EXPR firefly_filter_source_count "${firefly_filter_source_count}+1")
        list(
            APPEND
            firefly_web_adapted_sources
            "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/traversal/NodeFilterAdapter.cpp"
        )
    elseif(source STREQUAL "Bindings/NodeIterator.cpp"
           OR source STREQUAL "${firefly_web_binary_dir}/Bindings/NodeIterator.cpp")
        math(EXPR firefly_iterator_binding_count "${firefly_iterator_binding_count}+1")
        list(
            APPEND
            firefly_web_adapted_sources
            "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/traversal/NodeIteratorBindingAdapter.cpp"
        )
    elseif(source STREQUAL "Bindings/TreeWalker.cpp"
           OR source STREQUAL "${firefly_web_binary_dir}/Bindings/TreeWalker.cpp")
        math(EXPR firefly_walker_binding_count "${firefly_walker_binding_count}+1")
        list(
            APPEND
            firefly_web_adapted_sources
            "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/traversal/TreeWalkerBindingAdapter.cpp"
        )
    elseif(IS_ABSOLUTE "${source}" OR source MATCHES "^\\$<")
        list(APPEND firefly_web_adapted_sources "${source}")
    elseif(EXISTS "${firefly_web_source_dir}/${source}")
        list(APPEND firefly_web_adapted_sources "${firefly_web_source_dir}/${source}")
    else()
        # Upstream's relative generated sources resolve in its binary directory.
        list(APPEND firefly_web_adapted_sources "${firefly_web_binary_dir}/${source}")
    endif()
endforeach()
if(NOT firefly_iterator_binding_count EQUAL 1
   OR NOT firefly_walker_binding_count EQUAL 1
   OR NOT firefly_filter_source_count EQUAL 1
   OR NOT firefly_callback_source_count EQUAL 1
   OR NOT firefly_timer_source_count EQUAL 1
   OR NOT firefly_observer_source_count EQUAL 1
   OR NOT firefly_listener_source_count EQUAL 1)
    message(
        FATAL_ERROR
            "Expected exactly one callback, timer, observer, listener, node filter translation unit; review upstream sources"
    )
endif()
# Owned adapters compile as LibWeb units, so they need our subsystem include root independently of
# the firefly-isolated-world consumer target.
foreach(source IN LISTS firefly_web_adapted_sources)
    # This is a literal path prefix, not a regex. Native Windows backslashes and metacharacters in a
    # checkout path must not suppress owned includes.
    string(FIND "${source}" "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/"
                firefly_owned_source_prefix)
    if(firefly_owned_source_prefix EQUAL 0)
        set_property(
            SOURCE "${source}" TARGET_DIRECTORY LibWeb
            APPEND
            PROPERTY INCLUDE_DIRECTORIES "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge")
    endif()
endforeach()
set_property(TARGET LibWeb PROPERTY SOURCES "${firefly_web_adapted_sources}")
add_dependencies(LibWeb check-firefly-upstream)
add_custom_target(
    check-firefly-callback-hooks
    COMMAND "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/tests/test_event_entries.py"
    COMMAND "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/tests/test_timer_map_adapter.py"
    COMMAND "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/check_renderer_hooks.py"
    VERBATIM)
add_dependencies(LibWeb check-firefly-callback-hooks)

# Explicit GC callbacks name their owner through self or an actual captured global. Compose complete
# map expressions; a token macro corrupts those scopes.
set(firefly_timer_entries "${CMAKE_BINARY_DIR}/firefly-adapters/WindowOrWorkerGlobalScope.inc")
add_custom_command(
    OUTPUT "${firefly_timer_entries}"
    COMMAND
        "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/adapt_timer_map.py" --source
        "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/HTML/WindowOrWorkerGlobalScope.cpp" --header
        "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/HTML/WindowOrWorkerGlobalScope.h" --output
        "${firefly_timer_entries}"
    DEPENDS "${FIREFLY_SOURCE_DIR}/tooling/adapt_timer_map.py"
            "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/HTML/WindowOrWorkerGlobalScope.cpp"
            "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/HTML/WindowOrWorkerGlobalScope.h"
    VERBATIM)
add_custom_target(firefly-timer-entries DEPENDS "${firefly_timer_entries}")
add_dependencies(LibWeb firefly-timer-entries)
set_property(
    SOURCE "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/timers/TimerMapAdapter.cpp"
           TARGET_DIRECTORY LibWeb
    APPEND
    PROPERTY INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}/firefly-adapters")
set_property(
    DIRECTORY
    APPEND
    PROPERTY CMAKE_CONFIGURE_DEPENDS "${FIREFLY_SOURCE_DIR}/tooling/adapt_timer_map.py"
             "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/HTML/WindowOrWorkerGlobalScope.cpp"
             "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/HTML/WindowOrWorkerGlobalScope.h")

# Rename definitions only: preprocessor token renaming also bypasses guards at internal calls in the
# same upstream TU. Retain original algorithms while adapting explicit map, tracing, realm and
# document-scope seams.
set(firefly_event_entries "${CMAKE_BINARY_DIR}/firefly-adapters/EventTarget.inc")
add_custom_command(
    OUTPUT "${firefly_event_entries}"
    COMMAND
        "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/adapt_event_entries.py" --source
        "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/DOM/EventTarget.cpp" --output
        "${firefly_event_entries}"
    DEPENDS "${FIREFLY_SOURCE_DIR}/tooling/adapt_event_entries.py"
            "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/DOM/EventTarget.cpp"
    VERBATIM)
add_custom_target(firefly-event-entries DEPENDS "${firefly_event_entries}")
add_dependencies(LibWeb firefly-event-entries)
set_property(
    SOURCE "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/events/ListenerAdapter.cpp"
           TARGET_DIRECTORY LibWeb
    APPEND
    PROPERTY INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}/firefly-adapters")

# Upstream owns event storage and WebIDL bindings in Rust. Keep the shared C++ event cell
# responsible for tracing the Firefly snapshot cache.
include("${FIREFLY_SOURCE_DIR}/firefly/renderer/SourceAdapter.cmake")
set(event_trace_source "Libraries/LibWeb/DOM/Event.cpp")
set(event_trace_output "${CMAKE_BINARY_DIR}/firefly-adapters/Event.cpp")
set(event_value_composer "${FIREFLY_SOURCE_DIR}/tooling/rust-events/compose.py")
add_custom_command(
    OUTPUT "${event_trace_output}"
    COMMAND "${Python3_EXECUTABLE}" "${event_value_composer}" --trace-source
            "${LADYBIRD_SOURCE_DIR}/${event_trace_source}" --output "${event_trace_output}"
    DEPENDS "${event_value_composer}" "${LADYBIRD_SOURCE_DIR}/${event_trace_source}"
    VERBATIM)
add_custom_target(check-firefly-event-value-hooks DEPENDS "${event_trace_output}")
add_dependencies(LibWeb check-firefly-event-value-hooks)
firefly_replace_source(LibWeb "${event_trace_source}" "${event_trace_output}")
set(event_value_bridge
    "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/events/EventValueBridge.cpp")
target_sources(LibWeb PRIVATE "${event_value_bridge}")
set_property(
    SOURCE "${event_value_bridge}" "${event_trace_output}" TARGET_DIRECTORY LibWeb
    APPEND
    PROPERTY INCLUDE_DIRECTORIES "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge")

set(firefly_filter_entry "${CMAKE_BINARY_DIR}/firefly-adapters/NodeFilter.inc")
add_custom_command(
    OUTPUT "${firefly_filter_entry}"
    COMMAND
        "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/adapt_node_filter.py" --source
        "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/DOM/NodeFilter.cpp" --output
        "${firefly_filter_entry}"
    DEPENDS "${FIREFLY_SOURCE_DIR}/tooling/adapt_node_filter.py"
            "${LADYBIRD_SOURCE_DIR}/Libraries/LibWeb/DOM/NodeFilter.cpp"
    VERBATIM)
add_custom_target(firefly-node-filter-entry DEPENDS "${firefly_filter_entry}")
add_custom_target(
    check-firefly-node-filter-hook
    COMMAND "${Python3_EXECUTABLE}"
            "${FIREFLY_SOURCE_DIR}/tooling/tests/test_node_filter_adapter.py"
    DEPENDS firefly-node-filter-entry
    VERBATIM)
add_dependencies(LibWeb check-firefly-node-filter-hook)
set_property(
    SOURCE "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/traversal/NodeFilterAdapter.cpp"
           TARGET_DIRECTORY LibWeb
    APPEND
    PROPERTY INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}/firefly-adapters")

foreach(interface IN ITEMS NodeIterator TreeWalker)
    set(firefly_traversal_original "${firefly_web_binary_dir}/Bindings/${interface}.cpp")
    set(firefly_traversal_output "${CMAKE_BINARY_DIR}/firefly-adapters/${interface}Binding.inc")
    add_custom_command(
        OUTPUT "${firefly_traversal_output}"
        COMMAND
            "${Python3_EXECUTABLE}" "${FIREFLY_SOURCE_DIR}/tooling/adapt_traversal_filter.py"
            --source "${firefly_traversal_original}" --output "${firefly_traversal_output}"
            --interface "${interface}"
        DEPENDS "${FIREFLY_SOURCE_DIR}/tooling/adapt_traversal_filter.py"
                "${firefly_traversal_original}"
        VERBATIM)
    add_custom_target(firefly-${interface}-filter-binding DEPENDS "${firefly_traversal_output}")
    add_dependencies(LibWeb firefly-${interface}-filter-binding)
    set_property(
        SOURCE
            "${FIREFLY_SOURCE_DIR}/firefly/renderer-bridge/callbacks/traversal/${interface}BindingAdapter.cpp"
            TARGET_DIRECTORY
            LibWeb
        APPEND
        PROPERTY INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}/firefly-adapters")
endforeach()
add_custom_target(
    check-firefly-traversal-filter-hooks
    COMMAND
        "${Python3_EXECUTABLE}"
        "${FIREFLY_SOURCE_DIR}/tooling/tests/test_traversal_filter_adapter.py" --bindings
        "${firefly_web_binary_dir}/Bindings"
    DEPENDS firefly-NodeIterator-filter-binding firefly-TreeWalker-filter-binding
    VERBATIM)
add_dependencies(LibWeb check-firefly-traversal-filter-hooks)
