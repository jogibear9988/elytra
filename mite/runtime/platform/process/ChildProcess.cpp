/**
 * Owns spawned processes, native pipes and pending exit/close notifications. Native callbacks
 * return through the runtime loop; argument/environment snapshots cannot retain mutable JS
 * storage.
 */

#include "platform/process/ChildProcess.h"
#include "core/EventLoop.h"
#include "core/GCCaptures.h"
#include "platform/UV.h"
#include "platform/process/ChildProcessSync.h"
#include <LibJS/Runtime/AbstractOperations.h>
#include <LibJS/Runtime/Array.h>
#include <LibJS/Runtime/Error.h>
#include <LibJS/Runtime/NativeFunction.h>
#include <LibJS/Runtime/TypedArray.h>
#include <LibJS/Runtime/ValueInlines.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Mite {
namespace {
    JS::Value text(JS::VM& vm, char const* value)
    {
        return JS::PrimitiveString::create(vm,
            Utf16String::from_utf8_with_replacement_character(StringView(value, strlen(value))));
    }

    JS::ThrowCompletionOr<std::string> string(JS::VM& vm, JS::Value value)
    {
        if (!value.is_string())
            return vm.throw_completion<JS::TypeError>("Invalid internal process string"_utf16);
        auto bytes = MUST(value.as_string().utf16_string_view().to_byte_string());
        if (bytes.contains('\0'))
            return vm.throw_completion<JS::TypeError>("NUL in internal process string"_utf16);
        return std::string(bytes.characters(), bytes.length());
    }

    JS::ThrowCompletionOr<std::vector<std::string>> strings(JS::VM& vm, JS::Value value)
    {
        if (!value.is_object() || !is<JS::Array>(value.as_object()))
            return vm.throw_completion<JS::TypeError>("Invalid internal process array"_utf16);
        auto& array = value.as_object();
        auto size = TRY(TRY(array.get("length"_utf16)).to_u32(vm));
        std::vector<std::string> result;
        for (uint32_t i = 0; i < size; ++i)
            result.push_back(TRY(string(vm, TRY(array.get(i)))));
        return result;
    }

    std::vector<char*> pointers(std::vector<std::string>& strings)
    {
        std::vector<char*> result;
        for (auto& item : strings)
            result.push_back(item.data());
        result.push_back(nullptr);
        return result;
    }

    JS::ThrowCompletionOr<int> integer(JS::VM& vm, JS::Value value, int minimum, int maximum)
    {
        if (!value.is_number() || !std::isfinite(value.as_double())
            || std::trunc(value.as_double()) != value.as_double() || value.as_double() < minimum
            || value.as_double() > maximum)
            return vm.throw_completion<JS::TypeError>("Invalid internal process integer"_utf16);
        return static_cast<int>(value.as_double());
    }

    struct SpawnSpec {
        std::string file;
        std::vector<std::string> arguments;
        std::vector<std::string> environment;
        std::string cwd;
        std::array<int, 4> modes {};
        unsigned flags {};
        bool ipc {};
    };

    JS::ThrowCompletionOr<SpawnSpec> read_spawn_spec(JS::VM& vm, JS::Value value)
    {
        auto object = TRY(value.to_object(vm));
        SpawnSpec spec {
            TRY(string(vm, TRY(object->get("file"_utf16)))),
            TRY(strings(vm, TRY(object->get("args"_utf16)))),
            TRY(strings(vm, TRY(object->get("env"_utf16)))),
            TRY(string(vm, TRY(object->get("cwd"_utf16)))),
        };

        auto stdio = TRY(TRY(object->get("stdio"_utf16)).to_object(vm));
        if (TRY(object->get("detached"_utf16)).to_boolean())
            spec.flags |= UV_PROCESS_DETACHED;
        if (TRY(object->get("windowsHide"_utf16)).to_boolean())
            spec.flags |= UV_PROCESS_WINDOWS_HIDE;
        if (TRY(object->get("windowsVerbatimArguments"_utf16)).to_boolean())
            spec.flags |= UV_PROCESS_WINDOWS_VERBATIM_ARGUMENTS;
        for (size_t i = 0; i < 3; ++i)
            spec.modes[i] = TRY(integer(vm, TRY(stdio->get(i)), -2, 0x7fffffff));
        auto extra_mode = TRY(stdio->get(3));
        spec.ipc = !extra_mode.is_undefined();
        if (spec.ipc && TRY(integer(vm, extra_mode, -3, -3)) != -3)
            return vm.throw_completion<JS::TypeError>("Invalid internal IPC mode"_utf16);
        spec.modes[3] = -3;
        if (spec.arguments.empty() || spec.file.empty())
            return vm.throw_completion<JS::TypeError>("Empty internal process command"_utf16);
        return spec;
    }

    uv_process_options_t spawn_options(SpawnSpec const& spec, std::vector<char*>& arguments,
        std::vector<char*>& environment, std::span<uv_stdio_container_t> handles,
        uv_exit_cb on_exit)
    {
        uv_process_options_t options {};
        options.file = spec.file.c_str();
        options.args = arguments.data();
        options.env = environment.data();
        options.cwd = spec.cwd.empty() ? nullptr : spec.cwd.c_str();
        options.flags = spec.flags;
        options.stdio = handles.data();
        options.stdio_count = static_cast<int>(handles.size());
        options.exit_cb = on_exit;
        return options;
    }

    JS::ThrowCompletionOr<JS::Value> spawn_sync(JS::VM& vm, JS::Realm& realm)
    {
        auto spec = TRY(read_spawn_spec(vm, vm.argument(0)));
        if (spec.ipc)
            return vm.throw_completion<JS::TypeError>("Synchronous process cannot use IPC"_utf16);
        auto timeout = TRY(integer(vm, vm.argument(1), 0, 0x7fffffff));
        auto limit = TRY(integer(vm, vm.argument(2), 0, maximum_sync_child_bytes));
        auto kill_signal = TRY(integer(vm, vm.argument(3), 1, 0x7fffffff));
        auto data = vm.argument(4);
        std::vector<char> input;
        if (!data.is_undefined()) {
            if (!data.is_object() || !is<JS::Uint8Array>(data.as_object()))
                return vm.throw_completion<JS::TypeError>("Invalid internal process input"_utf16);
            auto& view = static_cast<JS::Uint8Array&>(data.as_object());
            auto witness = JS::make_typed_array_with_buffer_witness_record(
                view, JS::ArrayBuffer::Order::SeqCst);
            if (JS::is_typed_array_out_of_bounds(witness))
                return vm.throw_completion<JS::TypeError>("Detached process input"_utf16);
            auto length = JS::typed_array_byte_length(witness);
            if (length > maximum_sync_child_bytes)
                return vm.throw_completion<JS::RangeError>(
                    "Process input exceeds byte limit"_utf16);
            if (length) {
                auto* bytes = reinterpret_cast<char const*>(
                    view.viewed_array_buffer()->data_at(view.byte_offset()));
                input.assign(bytes, bytes + length);
            }
        }

        auto arguments = pointers(spec.arguments);
        auto environment = pointers(spec.environment);
        auto options = spawn_options(spec, arguments, environment, {}, nullptr);
        auto child = run_sync_child(options, std::span(spec.modes).first<3>(), std::move(input),
            timeout, static_cast<size_t>(limit), kill_signal);
        GC::Root result { JS::Object::create(realm, nullptr) };
        result->define_direct_property("pid"_utf16, JS::Value(child.pid), JS::default_attributes);
        result->define_direct_property(
            "error"_utf16, JS::Value(child.error), JS::default_attributes);
        result->define_direct_property(
            "signal"_utf16, JS::Value(child.term_signal), JS::default_attributes);
        result->define_direct_property("status"_utf16,
            child.exited && !child.term_signal ? JS::Value(static_cast<double>(child.exit_code))
                                               : JS::js_null(),
            JS::default_attributes);
        if (child.pid) {
            for (size_t index = 1; index < child.output.size(); ++index) {
                if (!child.captured[index])
                    continue;
                auto const& bytes = child.output[index];
                GC::Root value { TRY(JS::Uint8Array::create(realm, bytes.size())) };
                if (!bytes.empty())
                    value->viewed_array_buffer()->overwrite(0, bytes.data(), bytes.size());
                result->define_direct_property(index == 1 ? "stdout"_utf16 : "stderr"_utf16,
                    value.ptr(), JS::default_attributes);
            }
        }

        return result.ptr();
    }

    struct Service;
    struct Child;
    struct Write;
    struct Shutdown;

    struct Pipe {
        Child* child {};
        int index {};
        uv_pipe_t handle {};
        bool initialized {}, reading {}, eof {};
        size_t pending_writes {}, pending_bytes {};

        uv_stream_t* stream()
        {
            return reinterpret_cast<uv_stream_t*>(&handle);
        }

        uv_handle_t* base()
        {
            return reinterpret_cast<uv_handle_t*>(&handle);
        }
    };

    struct Child {
        Service& owner;
        uint64_t id;
        GC::Root<JS::FunctionObject> callback;
        GC::Root<AsyncCarrier> context;
        uv_process_t process {};
        std::array<Pipe, 4> pipes {};
        size_t handles {};
        bool process_initialized {}, started {}, exited {};

        uv_handle_t* base()
        {
            return reinterpret_cast<uv_handle_t*>(&process);
        }
    };

    struct Service {
        void visit_capture_edges(GC::Cell::Visitor& visitor) const
        {
            visitor.visit(realm);
            for (auto const& entry : children)
                visitor.visit(entry.second->callback.ptr());
        }

        JS::VM& vm;
        JS::Realm& realm;
        EventLoop& loop;
        uint64_t next_id { 1 };
        std::unordered_map<uint64_t, Child*> children;
        std::unordered_set<Write*> writes;
        std::unordered_set<Shutdown*> shutdowns;
        uint64_t child_endpoint {};
        bool endpoint_attached {}, stopping {};

        ~Service()
        {
            VERIFY(children.empty());
            VERIFY(writes.empty() && shutdowns.empty());
        }

        Child* get(JS::Value value)
        {
            if (!value.is_number() || !std::isfinite(value.as_double())
                || std::trunc(value.as_double()) != value.as_double() || value.as_double() < 1
                || value.as_double() >= 9007199254740992.0)
                return nullptr;
            auto it = children.find(static_cast<uint64_t>(value.as_double()));
            return it == children.end() ? nullptr : it->second;
        }

        Pipe* pipe(JS::Value id, int index)
        {
            auto* child = get(id);
            if (!child)
                return nullptr;
            auto& pipe = child->pipes[static_cast<size_t>(index)];
            return pipe.initialized && !uv_is_closing(pipe.base()) ? &pipe : nullptr;
        }

        void emit(Child& child, char const* kind, int index = -1,
            JS::Value value = JS::js_undefined(), int signal = 0)
        {
            if (!child.callback)
                return;
            loop.dispatch([&] {
                AsyncContext::Scope context(loop.async_context(), child.context.ptr());
                return JS::call(vm, *child.callback, JS::js_undefined(), text(vm, kind),
                    JS::Value(index), value, JS::Value(signal));
            });
        }

        void released(Child& child)
        {
            VERIFY(child.handles);
            if (--child.handles == 0) {
                if (child_endpoint == child.id)
                    child_endpoint = 0;
                children.erase(child.id);
                delete &child;
            }
        }

        void close(Pipe& pipe)
        {
            if (!pipe.initialized || uv_is_closing(pipe.base()))
                return;
            uv_read_stop(pipe.stream());
            pipe.reading = false;
            uv_close(pipe.base(), [](uv_handle_t* handle) {
                auto& pipe = *static_cast<Pipe*>(handle->data);
                auto& child = *pipe.child;
                child.owner.emit(child, "pipeClose", pipe.index);
                child.owner.released(child);
            });
        }

        void close(Child& child)
        {
            if (!child.process_initialized || uv_is_closing(child.base()))
                return;
            uv_close(child.base(), [](uv_handle_t* handle) {
                auto& child = *static_cast<Child*>(handle->data);
                child.owner.emit(child, "processClose");
                child.owner.released(child);
            });
        }
    };

    struct Write {
        Pipe& pipe;
        uv_write_t request {};
        std::vector<char> bytes;
        GC::Root<JS::FunctionObject> callback;
        GC::Root<AsyncCarrier> context;
    };

    struct Shutdown {
        Pipe& pipe;
        uv_shutdown_t request {};
        GC::Root<JS::FunctionObject> callback;
        GC::Root<AsyncCarrier> context;
    };

    JS::ThrowCompletionOr<JS::Value> read_pipe(Service&, Pipe* pipe, bool enabled)
    {
        if (!pipe)
            return JS::Value(UV_EBADF);
        if (!enabled) {
            pipe->reading = false;
            return JS::Value(uv_read_stop(pipe->stream()));
        }

        if (pipe->reading || pipe->eof)
            return JS::Value(0);
        auto status = uv_read_start(
            pipe->stream(),
            [](uv_handle_t*, size_t size, uv_buf_t* buffer) {
                size = std::min(size, size_t { 65536 });
                buffer->base = static_cast<char*>(malloc(size));
                buffer->len = buffer->base ? size : 0;
            },
            [](uv_stream_t* stream, ssize_t count, uv_buf_t const* buffer) {
                auto& pipe = *static_cast<Pipe*>(stream->data);
                auto& child = *pipe.child;
                auto& owner = child.owner;
                if (count > 0 && child.callback)
                    owner.loop.dispatch([&]() -> JS::ThrowCompletionOr<JS::Value> {
                        AsyncContext::Scope context(
                            owner.loop.async_context(), child.context.ptr());
                        GC::Root bytes { TRY(
                            JS::Uint8Array::create(owner.realm, static_cast<size_t>(count))) };
                        bytes->viewed_array_buffer()->overwrite(
                            0, buffer->base, static_cast<size_t>(count));
                        return JS::call(owner.vm, *child.callback, JS::js_undefined(),
                            text(owner.vm, "data"), JS::Value(pipe.index), JS::Value(bytes.ptr()),
                            JS::Value(0));
                    });
                else if (count < 0) {
                    uv_read_stop(stream);
                    pipe.reading = false;
                    pipe.eof = true;
                    owner.emit(child, count == UV_EOF ? "end" : "pipeError", pipe.index,
                        JS::Value(static_cast<int>(count)));
                }

                free(buffer->base);
            });
        if (!status)
            pipe->reading = true;
        return JS::Value(status);
    }

    JS::ThrowCompletionOr<JS::Value> write_pipe(
        JS::VM& vm, Pipe* pipe, JS::Value data, JS::Value callback)
    {
        if (!pipe)
            return JS::Value(UV_EPIPE);

        if (!data.is_object() || !is<JS::Uint8Array>(data.as_object()) || !callback.is_function())
            return vm.throw_completion<JS::TypeError>("Invalid internal process write"_utf16);
        auto& array = static_cast<JS::Uint8Array&>(data.as_object());
        auto witness = JS::make_typed_array_with_buffer_witness_record(
            array, JS::ArrayBuffer::Order::SeqCst);
        if (JS::is_typed_array_out_of_bounds(witness))
            return vm.throw_completion<JS::TypeError>("Detached process write"_utf16);
        auto size = JS::typed_array_byte_length(witness);
        if (size > (pipe->index == 3 ? 1048576u : 0x7fffffffu))
            return vm.throw_completion<JS::RangeError>(
                "Process pipe write exceeds byte limit"_utf16);
        if (pipe->index == 3
            && (pipe->pending_writes >= 64 || pipe->pending_bytes + size > 4194304))
            return JS::Value(UV_ENOBUFS);
        auto* write = new Write { *pipe, {}, {}, GC::Root { callback.as_function() },
            GC::Root { pipe->child->owner.loop.async_context().capture() } };
        if (size) {
            auto* bytes = reinterpret_cast<char const*>(
                array.viewed_array_buffer()->data_at(array.byte_offset()));
            write->bytes.assign(bytes, bytes + size);
        }

        pipe->child->owner.writes.insert(write);
        ++pipe->pending_writes;
        pipe->pending_bytes += size;
        write->request.data = write;
        auto buffer = uv_buf_init(write->bytes.data(), static_cast<unsigned int>(size));
        int status = uv_write(
            &write->request, pipe->stream(), &buffer, 1, [](uv_write_t* request, int status) {
                auto* write = static_cast<Write*>(request->data);
                auto& owner = write->pipe.child->owner;
                owner.writes.erase(write);
                --write->pipe.pending_writes;
                write->pipe.pending_bytes -= write->bytes.size();
                if (write->callback)
                    owner.loop.dispatch([&] {
                        AsyncContext::Scope context(
                            owner.loop.async_context(), write->context.ptr());
                        return JS::call(
                            owner.vm, *write->callback, JS::js_undefined(), JS::Value(status));
                    });
                delete write;
            });
        if (status) {
            pipe->child->owner.writes.erase(write);
            --pipe->pending_writes;
            pipe->pending_bytes -= size;
            delete write;
        }

        return JS::Value(status);
    }

    JS::ThrowCompletionOr<JS::Value> shutdown_pipe(JS::VM& vm, Pipe* pipe, JS::Value callback)
    {
        if (!pipe)
            return JS::Value(UV_EPIPE);
        if (!callback.is_function())
            return vm.throw_completion<JS::TypeError>("Invalid internal process shutdown"_utf16);
        auto* shutdown = new Shutdown { *pipe, {}, GC::Root { callback.as_function() },
            GC::Root { pipe->child->owner.loop.async_context().capture() } };
        pipe->child->owner.shutdowns.insert(shutdown);
        shutdown->request.data = shutdown;
        int status = uv_shutdown(
            &shutdown->request, pipe->stream(), [](uv_shutdown_t* request, int status) {
                auto* shutdown = static_cast<Shutdown*>(request->data);
                auto& owner = shutdown->pipe.child->owner;
                owner.shutdowns.erase(shutdown);
                if (shutdown->callback)
                    owner.loop.dispatch([&] {
                        AsyncContext::Scope context(
                            owner.loop.async_context(), shutdown->context.ptr());
                        return JS::call(
                            owner.vm, *shutdown->callback, JS::js_undefined(), JS::Value(status));
                    });
                delete shutdown;
            });
        if (status) {
            pipe->child->owner.shutdowns.erase(shutdown);
            delete shutdown;
        }

        return JS::Value(status);
    }

}

GC::Ref<JS::Object> create_child_process_host(JS::VM& vm, JS::Realm& realm, EventLoop& loop)
{
    auto service = std::make_shared<Service>(vm, realm, loop);
    loop.on_shutdown([service] {
        service->stopping = true;
        for (auto* write : service->writes)
            write->callback = nullptr;
        for (auto* shutdown : service->shutdowns)
            shutdown->callback = nullptr;
        // Node-style parent teardown closes owned monitoring/pipes, not the
        // independent OS process. Never call application JS during teardown.
        for (auto const& [id, child] : service->children) {
            child->callback = nullptr;
            for (auto& pipe : child->pipes)
                service->close(pipe);
            service->close(*child);
        }
    });
    GC::Root host { JS::Object::create(realm, nullptr) };
    host->define_native_function(realm, "spawn"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service), realm),
            [](auto& service, auto& realm, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto spec = TRY(read_spawn_spec(vm, vm.argument(0)));
                if (!vm.argument(1).is_function())
                    return vm.throw_completion<JS::TypeError>(
                        "Invalid internal process callback"_utf16);
                auto pipe_count = spec.ipc ? 4 : 3;
                auto arguments = pointers(spec.arguments);
                auto environment = pointers(spec.environment);
                VERIFY(service->next_id < 9007199254740992ULL);
                auto* child = new Child { *service, service->next_id++,
                    GC::Root { vm.argument(1).as_function() },
                    GC::Root { service->loop.async_context().capture() } };
                service->children.emplace(child->id, child);
                std::array<uv_stdio_container_t, 4> handles {};
                int status = 0;
                for (int i = 0; i < pipe_count; ++i) {
                    auto mode = spec.modes[static_cast<size_t>(i)];
                    auto& entry = handles[static_cast<size_t>(i)];
                    auto& pipe = child->pipes[static_cast<size_t>(i)];
                    pipe.child = child;
                    pipe.index = i;
                    if (mode == -1 || mode == -3) {
                        status = uv_pipe_init(&service->loop.native_loop(), &pipe.handle, 0);
                        if (status)
                            break;
                        pipe.initialized = true;
                        pipe.handle.data = &pipe;
                        ++child->handles;
                        entry.flags = static_cast<uv_stdio_flags>(UV_CREATE_PIPE
                            | (i == 3        ? UV_READABLE_PIPE | UV_WRITABLE_PIPE
                                    : i == 0 ? UV_READABLE_PIPE
                                             : UV_WRITABLE_PIPE));
#ifdef _WIN32
                        // Raw duplex IPC needs an overlapped child handle: synchronous
                        // Windows handles can serialize a pending read against writes.
                        if (i == 3)
                            entry.flags
                                = static_cast<uv_stdio_flags>(entry.flags | UV_NONBLOCK_PIPE);
#endif
                        entry.data.stream = pipe.stream();
                    } else if (mode == -2)
                        entry.flags = UV_IGNORE;
                    else {
                        entry.flags = UV_INHERIT_FD;
                        entry.data.fd = mode;
                    }
                }

                if (!status) {
                    auto options = spawn_options(spec, arguments, environment,
                        std::span(handles).first(static_cast<size_t>(pipe_count)),
                        [](uv_process_t* process, int64_t code, int signal) {
                            auto& child = *static_cast<Child*>(process->data);
                            child.exited = true;
                            child.owner.close(child.pipes[0]);
                            child.owner.emit(
                                child, "exit", -1, JS::Value(static_cast<double>(code)), signal);
                            child.owner.close(child);
                        });
                    status = uv_spawn(&service->loop.native_loop(), &child->process, &options);
                    child->process.data = child;
                    child->process_initialized = true;
                    ++child->handles;
                    child->started = !status;
                }

                GC::Root result { JS::Object::create(realm, nullptr) };
                result->define_direct_property(
                    "id"_utf16, JS::Value(static_cast<double>(child->id)), JS::default_attributes);
                result->define_direct_property(
                    "status"_utf16, JS::Value(status), JS::default_attributes);
                result->define_direct_property("pid"_utf16,
                    status ? JS::js_undefined()
                           : JS::Value(static_cast<double>(child->process.pid)),
                    JS::default_attributes);
                int mask = child->process_initialized ? 8 : 0;
                for (size_t i = 0; i < 4; ++i)
                    if (child->pipes[i].initialized)
                        mask |= i == 3 ? 16 : 1 << i;
                result->define_direct_property(
                    "handles"_utf16, JS::Value(mask), JS::default_attributes);
                if (status) {
                    for (auto& pipe : child->pipes)
                        service->close(pipe);
                    service->close(*child);
                    if (!child->handles) {
                        service->children.erase(child->id);
                        delete child;
                    }
                }

                return result.ptr();
            }),
        2, JS::default_attributes);
    host->define_native_function(realm, "spawnSync"_utf16,
        GC::create_function(vm.heap(), GC::captures(realm),
            [](auto& realm, JS::VM& vm) { return spawn_sync(vm, realm); }),
        5, JS::default_attributes);
    host->define_native_function(realm, "read"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto index = TRY(integer(vm, vm.argument(1), 1, 3));
                auto* pipe = service->pipe(vm.argument(0), index);
                return read_pipe(*service, pipe, vm.argument(2).to_boolean());
            }),
        3, JS::default_attributes);
    host->define_native_function(realm, "write"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto* pipe = service->pipe(vm.argument(0), 0);
                return write_pipe(vm, pipe, vm.argument(1), vm.argument(2));
            }),
        3, JS::default_attributes);
    host->define_native_function(realm, "shutdown"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto* pipe = service->pipe(vm.argument(0), 0);
                return shutdown_pipe(vm, pipe, vm.argument(1));
            }),
        2, JS::default_attributes);
    // Private fork IPC uses a fourth byte-only duplex stream. It intentionally
    // does not enable libuv handle passing or expose native descriptors to JS.
    host->define_native_function(realm, "ipcWrite"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                return write_pipe(
                    vm, service->pipe(vm.argument(0), 3), vm.argument(1), vm.argument(2));
            }),
        3, JS::default_attributes);
    host->define_native_function(realm, "ipcShutdown"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                return shutdown_pipe(vm, service->pipe(vm.argument(0), 3), vm.argument(1));
            }),
        2, JS::default_attributes);
    host->define_native_function(realm, "childIpcAttach"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto fd = TRY(integer(vm, vm.argument(0), 3, 3));
                if (!vm.argument(1).is_function())
                    return vm.throw_completion<JS::TypeError>(
                        "Invalid internal child IPC callback"_utf16);
                if (service->endpoint_attached || service->stopping)
                    return JS::Value(UV_EALREADY);
                service->endpoint_attached = true;
                auto* child = new Child { *service, service->next_id++,
                    GC::Root { vm.argument(1).as_function() },
                    GC::Root { service->loop.async_context().capture() } };
                service->children.emplace(child->id, child);
                auto& pipe = child->pipes[3];
                pipe.child = child;
                pipe.index = 3;
                auto status = uv_pipe_init(&service->loop.native_loop(), &pipe.handle, 0);
                if (!status) {
                    pipe.initialized = true;
                    pipe.handle.data = &pipe;
                    ++child->handles;
                    status = uv_pipe_open(&pipe.handle, fd);
                }

                if (status) {
                    child->callback = nullptr;
                    if (pipe.initialized)
                        service->close(pipe);
                    else {
                        service->children.erase(child->id);
                        delete child;
                    }
                } else
                    service->child_endpoint = child->id;
                return JS::Value(status);
            }),
        2, JS::default_attributes);
    host->define_native_function(realm, "childIpcRead"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                return read_pipe(*service,
                    service->pipe(JS::Value(static_cast<double>(service->child_endpoint)), 3),
                    vm.argument(0).to_boolean());
            }),
        1, JS::default_attributes);
    host->define_native_function(realm, "childIpcWrite"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                return write_pipe(vm,
                    service->pipe(JS::Value(static_cast<double>(service->child_endpoint)), 3),
                    vm.argument(0), vm.argument(1));
            }),
        2, JS::default_attributes);
    host->define_native_function(realm, "childIpcShutdown"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                return shutdown_pipe(vm,
                    service->pipe(JS::Value(static_cast<double>(service->child_endpoint)), 3),
                    vm.argument(0));
            }),
        1, JS::default_attributes);
    host->define_native_function(realm, "childIpcClose"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM&) -> JS::ThrowCompletionOr<JS::Value> {
                if (auto* pipe
                    = service->pipe(JS::Value(static_cast<double>(service->child_endpoint)), 3))
                    service->close(*pipe);
                return JS::js_undefined();
            }),
        0, JS::default_attributes);
    host->define_native_function(realm, "childIpcRef"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                if (auto* pipe
                    = service->pipe(JS::Value(static_cast<double>(service->child_endpoint)), 3)) {
                    if (vm.argument(0).to_boolean())
                        uv_ref(pipe->base());
                    else
                        uv_unref(pipe->base());
                }

                return JS::js_undefined();
            }),
        1, JS::default_attributes);
    host->define_native_function(realm, "closePipe"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto index = TRY(integer(vm, vm.argument(1), 0, 3));
                if (auto* pipe = service->pipe(vm.argument(0), index))
                    service->close(*pipe);
                return JS::js_undefined();
            }),
        2, JS::default_attributes);
    host->define_native_function(realm, "ref"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto index = TRY(integer(vm, vm.argument(1), -1, 3));
                auto* child = service->get(vm.argument(0));
                if (!child)
                    return JS::js_undefined();
                uv_handle_t* handle
                    = index == -1 && child->process_initialized && !uv_is_closing(child->base())
                    ? child->base()
                    : nullptr;
                if (index >= 0)
                    if (auto* pipe = service->pipe(vm.argument(0), index))
                        handle = pipe->base();
                if (handle) {
                    if (vm.argument(2).to_boolean())
                        uv_ref(handle);
                    else
                        uv_unref(handle);
                }

                return JS::js_undefined();
            }),
        3, JS::default_attributes);
    host->define_native_function(realm, "kill"_utf16,
        GC::create_function(realm.vm().heap(), GC::captures(shared_capture(service)),
            [](auto& service, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto signal = TRY(integer(vm, vm.argument(1), 0, 0x7fffffff));
                auto* child = service->get(vm.argument(0));
                if (!child || !child->started || child->exited || uv_is_closing(child->base()))
                    return JS::Value(UV_ESRCH);
                return JS::Value(uv_process_kill(&child->process, signal));
            }),
        2, JS::default_attributes);
    host->define_native_function(
        realm, "error"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto status = TRY(integer(vm, vm.argument(0), -65536, -1));
            GC::Root result { JS::Object::create(vm.realm(), nullptr) };
            result->define_direct_property(
                "code"_utf16, text(vm, uv_err_name(status)), JS::default_attributes);
            result->define_direct_property(
                "message"_utf16, text(vm, uv_strerror(status)), JS::default_attributes);
            return result.ptr();
        },
        1, JS::default_attributes);
    return *host;
}
}
