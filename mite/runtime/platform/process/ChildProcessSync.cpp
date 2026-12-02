/** Native synchronous child IO. The private loop cannot reenter the JavaScript realm. */

#include "platform/process/ChildProcessSync.h"

#include <AK/Assertions.h>
#include <algorithm>
#include <utility>

namespace Mite {
namespace {
    // Only this child and its stdio run on the private loop. In particular, a
    // synchronous spawn must not pump the realm, GUI, or other child processes.
    struct SyncChild : SyncChildResult {
        uv_loop_t loop {};
        uv_process_t process {};
        uv_timer_t timer {};
        uv_write_t write {};
        std::array<uv_pipe_t, 3> pipes {};
        std::array<char, 64 * 1024> scratch {};
        std::vector<char> input;
        size_t used {};
        size_t max_buffer {};
        int kill_signal {};

        void close_pipe(size_t index)
        {
            if (!captured[index])
                return;
            auto* handle = reinterpret_cast<uv_handle_t*>(&pipes[index]);
            if (!uv_is_closing(handle))
                uv_close(handle, nullptr);
        }

        void fail(int status)
        {
            if (!error)
                error = status;
            for (size_t index = 0; index < pipes.size(); ++index)
                close_pipe(index);
            if (pid && !exited)
                uv_process_kill(&process, kill_signal);
        }

        void start_read(size_t index)
        {
            auto* pipe = reinterpret_cast<uv_stream_t*>(&pipes[index]);
            auto status = uv_read_start(
                pipe,
                [](uv_handle_t* handle, size_t, uv_buf_t* buffer) {
                    auto& self = *static_cast<SyncChild*>(handle->data);
                    *buffer = uv_buf_init(
                        self.scratch.data(), static_cast<unsigned>(self.scratch.size()));
                },
                [](uv_stream_t* stream, ssize_t count, uv_buf_t const* buffer) {
                    auto& self = *static_cast<SyncChild*>(stream->data);
                    auto index = stream == reinterpret_cast<uv_stream_t*>(&self.pipes[1]) ? 1u : 2u;
                    if (count < 0) {
                        if (count != UV_EOF)
                            self.fail(static_cast<int>(count));
                        self.close_pipe(index);
                    } else if (count > 0) {
                        auto length = std::min(
                            static_cast<size_t>(count), maximum_sync_child_bytes - self.used);
                        auto& target = self.output[index];
                        target.insert(target.end(), buffer->base, buffer->base + length);
                        self.used += length;
                        if (self.used > self.max_buffer || length < static_cast<size_t>(count))
                            self.fail(UV_ENOBUFS);
                    }
                });
            if (status)
                fail(status);
        }

        void start_input()
        {
            if (!captured[0])
                return;
            if (input.empty()) {
                close_pipe(0);
                return;
            }

            write.data = this;
            auto bytes = uv_buf_init(input.data(), static_cast<unsigned>(input.size()));
            auto status = uv_write(&write, reinterpret_cast<uv_stream_t*>(&pipes[0]), &bytes, 1,
                [](uv_write_t* request, int status) {
                    auto& self = *static_cast<SyncChild*>(request->data);
                    if (status && status != UV_ECANCELED)
                        self.fail(status);
                    self.close_pipe(0);
                });
            if (status)
                fail(status);
        }

        void run(uv_process_options_t options, std::span<int const, 3> modes, int timeout)
        {
            error = uv_loop_init(&loop);
            if (error)
                return;
            std::array<uv_stdio_container_t, 3> handles {};
            for (size_t index = 0; index < handles.size(); ++index) {
                auto& handle = handles[index];
                auto mode = modes[index];
                if (mode == -1) {
                    auto status = uv_pipe_init(&loop, &pipes[index], 0);
                    if (status) {
                        fail(status);
                        break;
                    }

                    captured[index] = true;
                    pipes[index].data = this;
                    handle.flags = static_cast<uv_stdio_flags>(
                        UV_CREATE_PIPE | (index == 0 ? UV_READABLE_PIPE : UV_WRITABLE_PIPE));
                    handle.data.stream = reinterpret_cast<uv_stream_t*>(&pipes[index]);
                } else if (mode == -2) {
                    handle.flags = UV_IGNORE;
                } else {
                    handle.flags = UV_INHERIT_FD;
                    handle.data.fd = mode;
                }
            }

            bool timer_initialized = false;
            if (!error && timeout) {
                auto status = uv_timer_init(&loop, &timer);
                if (status) {
                    fail(status);
                } else {
                    timer_initialized = true;
                    timer.data = this;
                    status = uv_timer_start(
                        &timer,
                        [](uv_timer_t* handle) {
                            static_cast<SyncChild*>(handle->data)->fail(UV_ETIMEDOUT);
                        },
                        static_cast<uint64_t>(timeout), 0);
                    if (status)
                        fail(status);
                    uv_unref(reinterpret_cast<uv_handle_t*>(&timer));
                }
            }

            if (!error) {
                options.stdio = handles.data();
                options.stdio_count = static_cast<int>(handles.size());
                options.exit_cb = [](uv_process_t* handle, int64_t code, int signal) {
                    auto& self = *static_cast<SyncChild*>(handle->data);
                    self.exited = true;
                    self.exit_code = code;
                    self.term_signal = signal;
                    uv_close(reinterpret_cast<uv_handle_t*>(handle), nullptr);
                };

                auto status = uv_spawn(&loop, &process, &options);
                if (status) {
                    uv_close(reinterpret_cast<uv_handle_t*>(&process), nullptr);
                    fail(status);
                } else {
                    process.data = this;
                    pid = process.pid;
                    for (size_t index = 1; index < pipes.size() && !error; ++index)
                        if (captured[index])
                            start_read(index);
                    if (!error)
                        start_input();
                    uv_run(&loop, UV_RUN_DEFAULT);
                }
            }

            if (timer_initialized)
                uv_close(reinterpret_cast<uv_handle_t*>(&timer), nullptr);
            uv_run(&loop, UV_RUN_DEFAULT);
            VERIFY(uv_loop_close(&loop) == 0);
        }
    };
}

SyncChildResult run_sync_child(uv_process_options_t options, std::span<int const, 3> modes,
    std::vector<char> input, int timeout, size_t max_buffer, int kill_signal)
{
    SyncChild child;
    child.input = std::move(input);
    child.max_buffer = max_buffer;
    child.kill_signal = kill_signal;
    child.run(options, modes, timeout);
    return std::move(static_cast<SyncChildResult&>(child));
}
}
