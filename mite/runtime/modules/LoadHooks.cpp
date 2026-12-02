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

void ModuleLoader::install_load_hook_host(JS::Object& host)
{
    host.define_native_function(m_realm, "setLoadDispatcher"_utf16,
        GC::create_function(m_vm.heap(), GC::captures(native_reference(*this)),
            [](auto& owner, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto dispatcher = vm.argument(0);
                if (!dispatcher.is_function() && !dispatcher.is_undefined())
                    return owner.get().error(
                        "ERR_INVALID_ARG_TYPE", "Load dispatcher must be a function", true);
                owner.get().m_load_hook_dispatcher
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

JS::ThrowCompletionOr<Utf16String> ModuleLoader::run_load_hooks(std::string const& identity,
    StringView format, JS::Value import_attributes, std::optional<std::string> const& source,
    LoadHookOptions options)
{
    if (m_loads_in_progress.size() >= 64 || !m_loads_in_progress.insert(identity).second)
        return error("ERR_MITE_LOAD_HOOK_REENTRY", "Recursive module load hook: " + identity);
    ScopeGuard finish = [&] { m_loads_in_progress.erase(identity); };
    GC::Root dispatcher { m_load_hook_dispatcher.ptr() };
    GC::RootVector<JS::Value> arguments;
    arguments.append(JS::PrimitiveString::create(m_vm, Utf16String::from_utf8(view(identity))));
    auto resolved_format
        = JS::Value(JS::PrimitiveString::create(m_vm, Utf16String::from_utf8(format)));
    arguments.append(options.unknown_extension ? JS::js_undefined() : resolved_format);
    arguments.append(import_attributes);
    // Existing source from file format discovery or data decoding is reused.
    // An explicitly typed file can short-circuit its source read.
    auto snapshot = JS::js_undefined();
    if (source.has_value())
        snapshot = JS::PrimitiveString::create(
            m_vm, Utf16String::from_utf8_with_replacement_character(view(*source)));
    arguments.append(snapshot);
    auto format_hint = JS::js_undefined();
    if (options.explicit_hint.has_value())
        format_hint = JS::PrimitiveString::create(m_vm, *options.explicit_hint);
    else if (options.format_hint == LoadHookOptions::Hint::Resolved)
        format_hint = resolved_format;
    else if (options.format_hint == LoadHookOptions::Hint::Ambiguous)
        format_hint = JS::js_null();
    arguments.append(format_hint);
    arguments.append(JS::Value(options.from_require));
    auto value = TRY(JS::call(m_vm, dispatcher.ptr(), JS::js_undefined(),
        ReadonlySpan<JS::Value> { arguments.data(), arguments.size() }));
    GC::Root result { value.as_object() };
    auto final_format = TRY(result->get("format"_utf16));
    if (!final_format.is_string()
        || final_format.as_string().utf16_string_view() != Utf16String::from_utf8(format))
        return error(
            "ERR_MITE_UNSUPPORTED_API", "Load hooks must retain the resolved format", true);
    auto transformed = TRY(result->get("source"_utf16));
    auto source_byte_limit = options.source_byte_limit;
    constexpr auto size_error = "Transformed data module exceeds its source budget";
    if (transformed.is_string()) {
        auto text = transformed.as_string().utf16_string();
        if (source_byte_limit
            && (text.length_in_code_units() > source_byte_limit
                || text.to_well_formed_utf8().byte_count() > source_byte_limit))
            return error("ERR_MITE_DATA_MODULE_LIMIT", size_error);
        return text;
    }

    auto bytes = TRY(native_byte_source(m_vm, transformed, true));
    if (source_byte_limit && bytes.length > source_byte_limit)
        return error("ERR_MITE_DATA_MODULE_LIMIT", size_error);
    return bytes.buffer->with_readonly_bytes(bytes.offset, bytes.length, [](ReadonlyBytes span) {
        return Utf16String::from_utf8_with_replacement_character(
            StringView(reinterpret_cast<char const*>(span.data()), span.size()));
    });
}

}
