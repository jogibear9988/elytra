/** Linux directory-tree monitoring over one owned inotify descriptor. */
#pragma once

#if defined(__linux__)
#include "platform/UV.h"

#include <AK/Function.h>
#include <string>
#include <unordered_map>

namespace Mite {

class LinuxRecursiveWatch {
public:
    using Receiver = Function<void(char const* filename, int events, int status)>;

    // Returns a libuv status. The owner closes any initialized poll handle,
    // including after a partially successful start.
    int start(uv_loop_t&, char const* path, Receiver);

    void stop();

    ~LinuxRecursiveWatch();

    uv_handle_t* handle();

    bool initialized() const;

private:
    int add_tree(int directory, std::string const& relative, size_t depth);

    int open_directory(std::string const& relative) const;

    void remove_tree(std::string const& relative);

    void poll(int status);

    void deliver(int watch_id, unsigned mask, char const* name);

    uv_poll_t m_poll {};
    int m_inotify { -1 };
    int m_root { -1 };
    bool m_initialized {};
    std::unordered_map<int, std::string> m_paths;
    Receiver m_receiver;
};

}
#endif
