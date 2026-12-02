/** Keep inotify watches and directory traversal anchored to the opened root. */
#include "platform/filesystem/LinuxRecursiveWatch.h"

#if defined(__linux__)
#include <AK/Assertions.h>
#include <AK/ScopeGuard.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/inotify.h>
#include <unistd.h>

namespace Mite {
namespace {
    constexpr size_t max_directories = 8192;
    constexpr size_t max_depth = 128;
    constexpr unsigned watched_events = IN_CREATE | IN_DELETE | IN_DELETE_SELF | IN_MOVE_SELF
        | IN_MOVED_FROM | IN_MOVED_TO | IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE;
    constexpr unsigned rename_events
        = IN_CREATE | IN_DELETE | IN_DELETE_SELF | IN_MOVE_SELF | IN_MOVED_FROM | IN_MOVED_TO;

    bool retired(int error)
    {
        return error == ENOENT || error == ENOTDIR || error == ELOOP;
    }
}

LinuxRecursiveWatch::~LinuxRecursiveWatch()
{
    VERIFY(m_inotify < 0 && m_root < 0);
}

uv_handle_t* LinuxRecursiveWatch::handle()
{
    return reinterpret_cast<uv_handle_t*>(&m_poll);
}

bool LinuxRecursiveWatch::initialized() const
{
    return m_initialized;
}

int LinuxRecursiveWatch::start(uv_loop_t& loop, char const* path, Receiver receiver)
{
    m_root = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (m_root < 0)
        return uv_translate_sys_error(errno);
    m_inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (m_inotify < 0)
        return uv_translate_sys_error(errno);
    auto status = add_tree(m_root, {}, 0);
    if (status)
        return status;

    status = uv_poll_init(&loop, &m_poll, m_inotify);
    if (status)
        return status;
    m_initialized = true;
    m_poll.data = this;
    m_receiver = move(receiver);
    return uv_poll_start(&m_poll, UV_READABLE, [](uv_poll_t* handle, int status, int) {
        static_cast<LinuxRecursiveWatch*>(handle->data)->poll(status);
    });
}

void LinuxRecursiveWatch::stop()
{
    if (m_initialized)
        uv_poll_stop(&m_poll);
    if (m_inotify >= 0) {
        close(m_inotify);
        m_inotify = -1;
    }

    if (m_root >= 0) {
        close(m_root);
        m_root = -1;
    }
}

int LinuxRecursiveWatch::add_tree(int directory, std::string const& relative, size_t depth)
{
    if (depth > max_depth || m_paths.size() >= max_directories)
        return UV_ENOSPC;

    // inotify accepts only a pathname. Resolving the already-open descriptor
    // avoids a pathname substitution between traversal and watch admission.
    auto descriptor_path = "/proc/self/fd/" + std::to_string(directory);
    auto watch_id = inotify_add_watch(
        m_inotify, descriptor_path.c_str(), watched_events | IN_ONLYDIR | IN_EXCL_UNLINK);
    if (watch_id < 0)
        return uv_translate_sys_error(errno);
    if (auto existing = m_paths.find(watch_id); existing != m_paths.end()) {
        // A mount or directory alias must not produce paths outside its
        // originally admitted subtree or create recursive traversal cycles.
        if (existing->second != relative)
            return UV_ELOOP;
        return 0;
    }

    m_paths.emplace(watch_id, relative);
    auto duplicate = fcntl(directory, F_DUPFD_CLOEXEC, 0);
    if (duplicate < 0)
        return uv_translate_sys_error(errno);
    auto* stream = fdopendir(duplicate);
    if (!stream) {
        auto error = errno;
        close(duplicate);
        return uv_translate_sys_error(error);
    }

    ScopeGuard close_stream = [&] { closedir(stream); };
    for (;;) {
        errno = 0;
        auto* entry = readdir(stream);
        if (!entry)
            return errno ? uv_translate_sys_error(errno) : 0;
        if ((entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN)
            || strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        auto child
            = openat(directory, entry->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (child < 0) {
            if (retired(errno))
                continue;
            return uv_translate_sys_error(errno);
        }

        ScopeGuard close_child = [&] { close(child); };
        auto child_path
            = relative.empty() ? std::string(entry->d_name) : relative + "/" + entry->d_name;
        auto status = add_tree(child, child_path, depth + 1);
        if (status)
            return status;
    }
}

int LinuxRecursiveWatch::open_directory(std::string const& relative) const
{
    auto directory = fcntl(m_root, F_DUPFD_CLOEXEC, 0);
    for (size_t start = 0; directory >= 0 && start < relative.size();) {
        auto end = relative.find('/', start);
        auto part = relative.substr(start, end == std::string::npos ? end : end - start);
        auto next
            = openat(directory, part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        auto error = errno;
        close(directory);
        if (next < 0) {
            errno = error;
            return -1;
        }

        directory = next;
        if (end == std::string::npos)
            break;
        start = end + 1;
    }

    return directory;
}

void LinuxRecursiveWatch::remove_tree(std::string const& relative)
{
    auto prefix = relative + "/";
    for (auto it = m_paths.begin(); it != m_paths.end();) {
        if (it->second == relative || it->second.starts_with(prefix)) {
            inotify_rm_watch(m_inotify, it->first);
            it = m_paths.erase(it);
        } else {
            ++it;
        }
    }
}

void LinuxRecursiveWatch::deliver(int watch_id, unsigned mask, char const* name)
{
    if (mask & IN_Q_OVERFLOW) {
        m_receiver(nullptr, 0, UV_ENOBUFS);
        return;
    }

    auto found = m_paths.find(watch_id);
    if (found == m_paths.end())
        return;
    if (mask & IN_IGNORED) {
        m_paths.erase(found);
        return;
    }

    auto relative = found->second;
    if (name)
        relative = relative.empty() ? std::string(name) : relative + "/" + name;
    if (name && (mask & IN_ISDIR)) {
        if (mask & (IN_DELETE | IN_MOVED_FROM))
            remove_tree(relative);
        if (mask & (IN_CREATE | IN_MOVED_TO)) {
            auto directory = open_directory(relative);
            if (directory < 0) {
                if (!retired(errno)) {
                    m_receiver(nullptr, 0, uv_translate_sys_error(errno));
                    return;
                }
            } else {
                ScopeGuard close_directory = [&] { close(directory); };
                auto depth
                    = static_cast<size_t>(1 + std::count(relative.begin(), relative.end(), '/'));
                auto status = add_tree(directory, relative, depth);
                if (status) {
                    m_receiver(nullptr, 0, status);
                    return;
                }
            }
        }
    }

    m_receiver(relative.empty() ? nullptr : relative.c_str(),
        mask & rename_events ? UV_RENAME : UV_CHANGE, 0);
}

void LinuxRecursiveWatch::poll(int status)
{
    if (status) {
        m_receiver(nullptr, 0, status);
        return;
    }

    // One bounded batch per event-loop turn. Leaving unread bytes on the
    // descriptor wakes libuv again without starving the rest of the loop.
    std::array<char, 64 * 1024> buffer;
    auto size = read(m_inotify, buffer.data(), buffer.size());
    if (size < 0) {
        if (errno != EAGAIN && errno != EINTR)
            m_receiver(nullptr, 0, uv_translate_sys_error(errno));
        return;
    }

    for (size_t offset = 0; m_inotify >= 0 && offset < static_cast<size_t>(size);) {
        inotify_event event {};
        auto remaining = static_cast<size_t>(size) - offset;
        if (remaining < sizeof(event)) {
            m_receiver(nullptr, 0, UV_EIO);
            return;
        }

        memcpy(&event, buffer.data() + offset, sizeof(event));
        if (event.len > remaining - sizeof(event)) {
            m_receiver(nullptr, 0, UV_EIO);
            return;
        }

        auto* name = event.len ? buffer.data() + offset + sizeof(event) : nullptr;
        if (name && !memchr(name, '\0', event.len)) {
            m_receiver(nullptr, 0, UV_EIO);
            return;
        }

        deliver(event.wd, event.mask, name && name[0] ? name : nullptr);
        offset += sizeof(event) + event.len;
    }
}

}
#endif
