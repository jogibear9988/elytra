/** Native-only result and byte limits shared with the synchronous child-process facade. */
#pragma once

#include "platform/UV.h"

#include <array>
#include <span>
#include <vector>

namespace Mite {

inline constexpr size_t maximum_sync_child_bytes = 64 * 1024 * 1024;

struct SyncChildResult {
    std::array<bool, 3> captured {};
    std::array<std::vector<char>, 3> output;
    int error {};
    int term_signal {};
    int64_t exit_code {};
    int pid {};
    bool exited {};
};

SyncChildResult run_sync_child(uv_process_options_t, std::span<int const, 3> modes,
    std::vector<char> input, int timeout, size_t max_buffer, int kill_signal);

}
