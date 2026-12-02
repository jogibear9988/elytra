/**
 * Bridge realm-local synchronous resolve hooks to the existing native resolvers.
 * Callbacks capture the loader only; retained nextResolve functions never borrow a
 * native stack frame. The owning VM/loader roots the dispatcher and active results.
 */
#include "core/GCCaptures.h"
#include "modules/ModuleLoader.h"
#include "modules/ModulePaths.h"
#include <LibJS/Runtime/AbstractOperations.h>
#include <LibJS/Runtime/Array.h>
#include <LibJS/Runtime/Intrinsics.h>
#include <LibJS/Runtime/NativeFunction.h>
#include <LibJS/Runtime/ValueInlines.h>
#include <LibURL/Parser.h>

namespace Mite {
using namespace ModulePaths;

static JS::Value hook_string(JS::VM& vm, std::string const& text)
{
    return JS::PrimitiveString::create(
        vm, Utf16String::from_utf8_with_replacement_character(view(text)));
}

static std::string hook_text(JS::Value value)
{
    VERIFY(value.is_string());
    return string(MUST(value.as_string().utf16_string_view().to_byte_string()));
}

JS::ThrowCompletionOr<JS::Value> ModuleLoader::run_resolve_hooks(std::string const& specifier,
    std::string const& parent, bool require, JS::Value attributes,
    std::vector<std::filesystem::path> const* paths, ResolutionPurpose purpose)
{
    if (!m_resolve_hook_dispatcher)
        return JS::js_undefined();
    GC::RootVector<JS::Value> values;
    if (paths) {
        for (auto const& path : *paths)
            values.append(hook_string(m_vm, path_string(path)));
    }

    GC::Root<JS::Object> array;
    if (paths)
        array = JS::Array::create_from(m_realm, values).ptr();
    return JS::call(m_vm, m_resolve_hook_dispatcher.ptr(), JS::js_undefined(),
        hook_string(m_vm, specifier), hook_string(m_vm, parent), JS::Value(require), attributes,
        array ? JS::Value(array.ptr()) : JS::js_undefined(),
        JS::Value(purpose == ResolutionPurpose::Metadata));
}

JS::ThrowCompletionOr<URL::URL> ModuleLoader::hook_result_url(JS::Object& result,
    std::string const& parent, Optional<Utf16String>* format_hint, bool* virtual_file)
{
    auto value = TRY(result.get("url"_utf16));
    if (!value.is_string())
        return error(
            "ERR_INVALID_RETURN_PROPERTY_VALUE", "Resolve hook url must be a string", true);
    auto text = hook_text(value);
    auto parsed = URL::Parser::basic_parse(view(text));
    if (!parsed.has_value())
        return error("ERR_INVALID_URL", "Resolve hook must return an absolute module URL", true);
    // Registered host exports are allowed, but private shim schemes are never a
    // public entry to the internal CJS/builtin/host bridge modules.
    if (parsed->scheme() == "mite-host"sv) {
        if (!m_host_modules.contains(text.substr(10)))
            return error("ERR_UNSUPPORTED_ESM_URL_SCHEME", "Unregistered host module URL");
    } else {
        bool allow_virtual = virtual_file && m_load_hook_dispatcher && parsed->scheme() == "file"sv;
        parsed = TRY(resolve(text, parent, nullptr, ResolutionPurpose::Load,
            allow_virtual ? virtual_file : nullptr));
        if (allow_virtual && *virtual_file) {
            auto short_circuit = TRY(result.get("shortCircuit"_utf16));
            auto path = url_path(*parsed);
            auto extension = path.extension();
            if (!short_circuit.is_boolean() || !short_circuit.as_bool() || extension == ".node"
                || extension == ".json" || extension == ".cjs")
                return error("ERR_MODULE_NOT_FOUND", "Cannot find module: " + path_string(path));
        }
    }

    auto format = TRY(result.get("format"_utf16));
    if (!format.is_nullish()) {
        if (!format.is_string())
            return error(
                "ERR_INVALID_RETURN_PROPERTY_VALUE", "Resolve hook format must be a string", true);
        auto expected = std::string("builtin");
        bool allow_loader_format = false;
        if (parsed->scheme() == "data"sv) {
            expected
                = TRY(data_module(*parsed)).format == DataModule::Format::Json ? "json" : "module";
        } else if (parsed->scheme() == "file"sv) {
            auto path = url_path(*parsed);
            auto extension = path.extension();
            allow_loader_format = format_hint && m_load_hook_dispatcher && extension != ".node"
                && !is_standard_module_extension(extension);
            if (virtual_file && *virtual_file)
                expected = "module";
            else if (!allow_loader_format)
                expected = extension == ".json" ? "json"
                    : TRY(is_es_module(path))   ? "module"
                                                : "commonjs";
        }

        if (!allow_loader_format && hook_text(format) != expected)
            return error("ERR_MITE_UNSUPPORTED_API", "Resolve format overrides are unsupported");
        if (format_hint)
            *format_hint = format.as_string().utf16_string();
    }

    return parsed.release_value();
}

JS::ThrowCompletionOr<ModuleLoader::RequireResolution> ModuleLoader::resolve_require_hooked(
    std::string const& request, std::filesystem::path const& parent,
    std::vector<std::filesystem::path> const* paths)
{
    auto parent_url = string(path_to_url(parent).serialize());
    auto value = TRY(run_resolve_hooks(request, parent_url, true, JS::js_undefined(), paths));
    if (value.is_undefined())
        return resolve_require(request, parent, nullptr, paths);
    GC::Root result { value.as_object() };
    auto url = TRY(hook_result_url(*result, parent_url));
    auto text = string(url.serialize());
    if (url.scheme() == "mite-host"sv) {
        auto name = text.substr(10);
        return RequireResolution { {}, {}, name, name };
    }

    if (url.scheme() == "node"sv) {
        auto name = text.substr(5);
        return RequireResolution { {}, name, request == name ? name : "node:" + name, {} };
    }

    if (url.scheme() == "data"sv)
        return error("ERR_MITE_UNSUPPORTED_REQUIRE_ESM",
            "Synchronous require of data ES modules is not implemented yet");
    return resolve_require(path_string(url_path(url)), parent);
}

void ModuleLoader::install_resolve_hook_host(JS::Object& host)
{
    host.define_direct_property(
        "requireModuleEnabled"_utf16, JS::Value(m_require_module), JS::Attribute::Enumerable);
    host.define_native_function(m_realm, "setResolveDispatcher"_utf16,
        GC::create_function(m_realm.vm().heap(), GC::captures(native_reference(*this)),
            [](auto& captured_self, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto* self = &captured_self.get();

                if (!vm.argument(0).is_function() || self->m_resolve_hook_dispatcher)
                    return self->error(
                        "ERR_INVALID_ARG_TYPE", "Resolve dispatcher must be installed once", true);
                self->m_resolve_hook_dispatcher = &vm.argument(0).as_object();
                return JS::js_undefined();
            }),
        1, JS::default_attributes);
    host.define_native_function(m_realm, "defaultResolve"_utf16,
        GC::create_function(m_realm.vm().heap(), GC::captures(native_reference(*this)),
            [](auto& captured_self, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto* self = &captured_self.get();

                if (!vm.argument(0).is_string() || !vm.argument(1).is_object())
                    return self->error("ERR_INVALID_ARG_TYPE",
                        "Resolve requires a string and context object", true);
                auto& context = vm.argument(1).as_object();
                auto parent = TRY(context.get("parentURL"_utf16));
                if (!parent.is_string())
                    return self->error(
                        "ERR_INVALID_ARG_TYPE", "Resolve parentURL must be a URL string", true);
                auto parent_text = hook_text(parent);
                auto parent_url = URL::Parser::basic_parse(view(parent_text));
                if (!parent_url.has_value()
                    || (parent_url->scheme() != "file"sv && parent_url->scheme() != "data"sv))
                    return self->error("ERR_MITE_UNSUPPORTED_API",
                        "Only file and data parent URLs are implemented");
                // Apply the same file URL host/separator/NUL validation as createRequire.
                auto encoded = parent_url->serialize_path();
                if (parent_url->scheme() == "file"sv
                    && (!parent_url->serialized_host().is_empty()
                        || parent_url->file_path().contains('\0')
                        || encoded.contains("%2f"sv, CaseSensitivity::CaseInsensitive)
                        || encoded.contains("%5c"sv, CaseSensitivity::CaseInsensitive)))
                    return self->error(
                        "ERR_INVALID_ARG_VALUE", "Invalid resolve parent file URL", true);
                auto conditions_value = TRY(context.get("conditions"_utf16));
                if (!conditions_value.is_object()
                    || !JS::Array::is_engine_class_of(conditions_value.as_object()))
                    return self->error(
                        "ERR_INVALID_ARG_TYPE", "Resolve conditions must be an array", true);
                GC::Root conditions_object { conditions_value.as_object() };
                auto length = TRY(conditions_object->get(vm.names.length)).as_double();
                if (length > 1024)
                    return self->error(
                        "ERR_MITE_RESOLVE_HOOK_LIMIT", "Too many resolve conditions");
                std::vector<std::string> conditions;
                for (u32 index = 0; index < length; ++index) {
                    auto condition = TRY(conditions_object->get(index));
                    if (!condition.is_string())
                        return self->error(
                            "ERR_INVALID_ARG_TYPE", "Resolve conditions must be strings", true);
                    conditions.push_back(hook_text(condition));
                }

                auto specifier = hook_text(vm.argument(0));
                bool require = vm.argument(2).to_boolean();
                auto purpose = vm.argument(4).to_boolean() ? ResolutionPurpose::Metadata
                                                           : ResolutionPurpose::Load;
                Optional<URL::URL> url;
                if (require) {
                    if (parent_url->scheme() != "file"sv)
                        return self->error("ERR_MITE_UNSUPPORTED_REQUIRE_ESM",
                            "CommonJS require needs a file parent");
                    std::vector<std::filesystem::path> paths;
                    bool has_paths = !vm.argument(3).is_undefined();
                    if (has_paths)
                        paths = TRY(self->lookup_paths(vm.argument(3)));
                    auto target = TRY(self->resolve_require(specifier, url_path(*parent_url),
                        &conditions, has_paths ? &paths : nullptr));
                    url = !target.host.empty()
                        ? URL::Parser::basic_parse(view("mite-host:" + target.host))
                        : !target.builtin.empty()
                        ? URL::Parser::basic_parse(view("node:" + target.builtin))
                        : Optional<URL::URL> { self->path_to_url(target.path) };
                } else {
                    url = TRY(self->resolve(specifier, parent_text, &conditions, purpose));
                }

                GC::Root result { JS::Object::create(
                    self->m_realm, self->m_realm.intrinsics().object_prototype()) };
                result->define_direct_property(
                    "url"_utf16, hook_string(vm, string(url->serialize())), JS::default_attributes);
                if (purpose == ResolutionPurpose::Metadata)
                    return result.ptr();

                // Data URL, builtin and CommonJS require resolution leave the
                // default format hint unset.
                if (!require && url->scheme() == "file"sv) {
                    auto path = url_path(*url);
                    auto extension = path.extension();
                    auto format = JS::js_undefined();
                    if (extension == ".json") {
                        format = hook_string(vm, "json");
                    } else if (extension.empty() || extension == ".js" || extension == ".cjs"
                        || extension == ".mjs") {
                        auto type = TRY(self->explicit_es_module(path));
                        // Let the load phase inspect ambiguous source. Resolve
                        // hooks can still redirect this URL before any source read.
                        format = type.has_value() ? hook_string(vm, *type ? "module" : "commonjs")
                                                  : JS::js_null();
                    }

                    result->define_direct_property("format"_utf16, format, JS::default_attributes);
                }

                return result.ptr();
            }),
        3, JS::default_attributes);
}
}
