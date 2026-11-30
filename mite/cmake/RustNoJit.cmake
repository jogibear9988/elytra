# The current LibJS pin defines clear_call_caches in all builds but calls it only with JIT enabled.
# Keep dead-code diagnostics visible in interpreter-only builds while upstream's -Dwarnings
# continues to reject every other warning.
if(NOT ENABLE_JS_JIT)
    string(APPEND RUSTC_TARGET_FLAGS " --force-warn=dead_code")
endif()
