/** Run trusted synchronous source hooks after resolution and before module parsing. */
#include "core/GCCaptures.h"
#include "core/NativeByteSource.h"
#include "modules/ModuleLoader.h"
#include "modules/ModulePaths.h"
#include <AK/ScopeGuard.h>
#include <LibJS/Runtime/AbstractOperations.h>
#include <LibJS/Runtime/NativeFunction.h>

namespace Mite {
using namespace ModulePaths;

void ModuleLoader::install_file_load_hook_host(JS::Object& host)
{
    host.define_native_function(m_realm, "setFileLoadDispatcher"_utf16,
        GC::create_function(m_vm.heap(), GC::captures(native_reference(*this)),
            [](auto& owner, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto dispatcher = vm.argument(0);
                if (!dispatcher.is_function() && !dispatcher.is_undefined())
                    return owner.get().error(
                        "ERR_INVALID_ARG_TYPE", "Load dispatcher must be a function", true);
                owner.get().m_file_load_hook_dispatcher
                    = dispatcher.is_function() ? &dispatcher.as_object() : nullptr;
                return JS::js_undefined();
            }),
        1, JS::default_attributes);
    host.define_native_function(m_realm, "readFileModuleSource"_utf16,
        GC::create_function(m_vm.heap(), GC::captures(native_reference(*this)),
            [](auto& owner, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto& loader = owner.get();
                if (!vm.argument(0).is_string())
                    return loader.error(
                        "ERR_INVALID_ARG_TYPE", "Module URL must be a string", true);
                auto id = string(vm.argument(0).as_string().utf16_string().to_well_formed_utf8());
                auto url = TRY(loader.resolve(id, id));
                if (url.scheme() != "file"sv)
                    return loader.error("ERR_UNSUPPORTED_ESM_URL_SCHEME", "Expected a file URL");
                auto path = url_path(url);
                auto source = read_module_source(path);
                if (!source.has_value())
                    return loader.error(
                        "ERR_MODULE_NOT_FOUND", "Cannot read module: " + path_string(path));
                return JS::PrimitiveString::create(
                    vm, Utf16String::from_utf8_with_replacement_character(view(*source)));
            }),
        1, JS::default_attributes);
}

JS::ThrowCompletionOr<Utf16String> ModuleLoader::run_file_load_hooks(std::string const& identity,
    JS::Value import_attributes, std::optional<std::string> const& source)
{
    if (m_file_loads_in_progress.size() >= 64 || !m_file_loads_in_progress.insert(identity).second)
        return error("ERR_MITE_LOAD_HOOK_REENTRY", "Recursive module load hook: " + identity);
    ScopeGuard finish = [&] { m_file_loads_in_progress.erase(identity); };
    GC::Root dispatcher { m_file_load_hook_dispatcher.ptr() };
    GC::RootVector<JS::Value> arguments;
    arguments.append(JS::PrimitiveString::create(m_vm, Utf16String::from_utf8(view(identity))));
    arguments.append(import_attributes);
    // Format discovery already read an ambiguous file. Its default load reuses
    // that snapshot, while an explicitly typed file can still short-circuit I/O.
    auto snapshot = JS::js_undefined();
    if (source.has_value())
        snapshot = JS::PrimitiveString::create(
            m_vm, Utf16String::from_utf8_with_replacement_character(view(*source)));
    arguments.append(snapshot);
    auto value = TRY(JS::call(m_vm, dispatcher.ptr(), JS::js_undefined(),
        ReadonlySpan<JS::Value> { arguments.data(), arguments.size() }));
    GC::Root result { value.as_object() };
    auto format = TRY(result->get("format"_utf16));
    if (!format.is_string() || format.as_string().utf16_string_view() != "module"_utf16)
        return error("ERR_MITE_UNSUPPORTED_API", "File load hooks must retain ESM format", true);
    auto transformed = TRY(result->get("source"_utf16));
    if (transformed.is_string())
        return transformed.as_string().utf16_string();
    auto bytes = TRY(native_byte_source(m_vm, transformed, true));
    return bytes.buffer->with_readonly_bytes(bytes.offset, bytes.length, [](ReadonlyBytes span) {
        return Utf16String::from_utf8_with_replacement_character(
            StringView(reinterpret_cast<char const*>(span.data()), span.size()));
    });
}

}
