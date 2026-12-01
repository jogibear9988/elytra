/** Monotonic nanoseconds and process CPU accounting; wall-clock adjustments cannot change them. */
#include "Timing.h"
#include "platform/UV.h"
#include <LibGC/Root.h>
#include <LibJS/Runtime/Array.h>
#include <LibJS/Runtime/Error.h>
#include <LibJS/Runtime/NativeFunction.h>
#include <LibJS/Runtime/VM.h>
#include <LibJS/Runtime/ValueInlines.h>
#include <chrono>
#include <cstring>

namespace Mite {
namespace {
    // Initialized once when the runtime is loaded, not once per VM/realm. Avoid
    // invoking libuv before its platform initialization during static startup.
    auto const process_start = std::chrono::steady_clock::now();
    // Pair the runtime's initial monotonic sample with one native epoch sample.
    // Only the origin uses wall time; later clock reads never consult Date or OS wall time.
    auto const process_epoch = std::chrono::system_clock::now();

    JS::Completion usage_error(JS::VM& vm, int status)
    {
        GC::Root error { JS::Error::create(vm.realm(),
            Utf16String::from_utf8(
                StringView(uv_strerror(status), std::strlen(uv_strerror(status))))) };
        error->define_direct_property("code"_utf16,
            JS::PrimitiveString::create(vm,
                Utf16String::from_utf8(
                    StringView(uv_err_name(status), std::strlen(uv_err_name(status))))),
            JS::default_attributes);
        error->define_direct_property("errno"_utf16, JS::Value(status), JS::default_attributes);
        error->define_direct_property("syscall"_utf16,
            JS::PrimitiveString::create(vm, "uv_getrusage"_utf16), JS::default_attributes);
        return JS::throw_completion(error);
    }

    JS::ThrowCompletionOr<uv_rusage_t> process_usage(JS::VM& vm)
    {
        uv_rusage_t usage {};
        if (auto status = uv_getrusage(&usage))
            return usage_error(vm, status);

        return usage;
    }

    double microseconds(uv_timeval_t const& value)
    {
        return static_cast<double>(value.tv_sec) * 1000000.0 + value.tv_usec;
    }
}

void install_performance_timing(JS::Realm& realm, JS::Object& host)
{
    host.define_direct_property("timeOrigin"_utf16,
        JS::Value(
            std::chrono::duration<double, std::milli>(process_epoch.time_since_epoch()).count()),
        JS::default_attributes);
    host.define_native_function(
        realm, "now"_utf16,
        +[](JS::VM&) -> JS::ThrowCompletionOr<JS::Value> {
            return JS::Value(std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - process_start)
                    .count());
        },
        0, JS::default_attributes);
}

void install_process_timing(JS::Realm& realm, JS::Object& host)
{
    host.define_native_function(
        realm, "monotonicTime"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto nanos = uv_hrtime();
            // Quotient/remainder stay exact in Number; never round the u64 total
            // through a double before JS reconstructs the BigInt result.
            JS::Value pair[] { JS::Value(static_cast<double>(nanos / 1000000000)),
                JS::Value(static_cast<double>(nanos % 1000000000)) };
            return JS::Array::create_from(vm.realm(), pair);
        },
        0, JS::default_attributes);
    host.define_native_function(
        realm, "processUptime"_utf16,
        +[](JS::VM&) -> JS::ThrowCompletionOr<JS::Value> {
            return JS::Value(
                std::chrono::duration<double>(std::chrono::steady_clock::now() - process_start)
                    .count());
        },
        0, JS::default_attributes);
    host.define_native_function(
        realm, "cpuTime"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto usage = TRY(process_usage(vm));
            JS::Value pair[] { JS::Value(microseconds(usage.ru_utime)),
                JS::Value(microseconds(usage.ru_stime)) };
            return JS::Array::create_from(vm.realm(), pair);
        },
        0, JS::default_attributes);
    host.define_native_function(
        realm, "resourceUsage"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto usage = TRY(process_usage(vm));
            auto& realm = vm.realm();
            auto result = JS::Object::create(realm, realm.intrinsics().object_prototype());
            auto put = [&](Utf16FlyString const& name, double value) {
                result->define_direct_property(name, JS::Value(value), JS::default_attributes);
            };

            put("userCPUTime"_utf16, microseconds(usage.ru_utime));
            put("systemCPUTime"_utf16, microseconds(usage.ru_stime));
            put("maxRSS"_utf16, usage.ru_maxrss);
            put("sharedMemorySize"_utf16, usage.ru_ixrss);
            put("unsharedDataSize"_utf16, usage.ru_idrss);
            put("unsharedStackSize"_utf16, usage.ru_isrss);
            put("minorPageFault"_utf16, usage.ru_minflt);
            put("majorPageFault"_utf16, usage.ru_majflt);
            put("swappedOut"_utf16, usage.ru_nswap);
            put("fsRead"_utf16, usage.ru_inblock);
            put("fsWrite"_utf16, usage.ru_oublock);
            put("ipcSent"_utf16, usage.ru_msgsnd);
            put("ipcReceived"_utf16, usage.ru_msgrcv);
            put("signalsCount"_utf16, usage.ru_nsignals);
            put("voluntaryContextSwitches"_utf16, usage.ru_nvcsw);
            put("involuntaryContextSwitches"_utf16, usage.ru_nivcsw);
            return result;
        },
        0, JS::default_attributes);
}
}
