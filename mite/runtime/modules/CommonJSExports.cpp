/** Discover CommonJS exports without executing applications; snapshot values only at ESM
 * evaluation. */
#include "BuiltinSources.h"
#include "modules/ModuleLoader.h"
#include "modules/ModulePaths.h"
#include <AK/HashTable.h>
#include <AK/ScopeGuard.h>
#include <LibJS/Runtime/AbstractOperations.h>
#include <LibJS/Runtime/Array.h>
#include <LibJS/Runtime/Error.h>
#include <LibJS/Runtime/ValueInlines.h>
#include <LibJS/Script.h>

namespace Mite {
using namespace ModulePaths;

// Quote UTF-16 code units rather than replacing malformed surrogates via UTF-8.
// Export names are source data, never executable generated identifiers.
std::string ModuleLoader::quote_export_name(Utf16String const& name)
{
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (size_t i = 0; i < name.length_in_code_units(); ++i) {
        auto unit = name.code_unit_at(i);
        if (unit >= 0x20 && unit < 0x7f && unit != '"' && unit != '\\') {
            result += static_cast<char>(unit);
        } else {
            result += "\\u";
            for (int shift = 12; shift >= 0; shift -= 4)
                result += hex[(unit >> shift) & 15];
        }
    }

    result += '"';
    return result;
}

JS::ThrowCompletionOr<std::vector<Utf16String>> ModuleLoader::commonjs_export_names(
    std::filesystem::path const& filename, size_t depth, CommonJSAnalysis* analysis)
{
    auto identity = path_string(filename);
    auto& names_cache = analysis ? analysis->names : m_commonjs_export_names;
    if (auto found = names_cache.find(identity); found != names_cache.end())
        return found->second;
    if (depth > 512)
        return error("ERR_MITE_MODULE_LIMIT", "CommonJS reexport analysis depth exceeded");
    if (!m_commonjs_lexer) {
        auto parsed = JS::Script::parse(Utf16String::from_utf8(StringView(MITE_CJS_LEXER_SOURCE,
                                            sizeof(MITE_CJS_LEXER_SOURCE) - 1)),
            m_realm, "mite:internal/cjs-lexer"sv);
        if (parsed.is_error())
            return m_vm.throw_completion<JS::SyntaxError>(parsed.error().first().to_utf16_string());
        GC::Root script { parsed.release_value() };
        GC::Root factory { TRY(m_vm.run(*script)).as_object() };
        GC::Root host { JS::Object::create(m_realm, nullptr) };
        auto parser = TRY(JS::call(m_vm, factory, JS::js_undefined(), JS::Value(host.ptr())));
        m_commonjs_lexer = parser.as_object();
    }

    Optional<Utf16String> source;
    if (analysis) {
        auto prepared = analysis->sources.find(identity);
        if (prepared == analysis->sources.end() && m_load_hook_dispatcher) {
            auto url = string(path_to_url(filename).serialize());
            auto transformed = TRY(run_load_hooks(url, "commonjs"sv, JS::js_undefined(), {},
                { .format_hint = LoadHookOptions::Hint::Unspecified, .from_require = true }));
            prepared = analysis->sources.emplace(identity, std::move(transformed)).first;
        }

        if (prepared != analysis->sources.end())
            source = prepared->second;
    }

    if (!source.has_value()) {
        auto contents = read_module_source(filename);
        if (!contents.has_value())
            return error("MODULE_NOT_FOUND", "Cannot read module " + identity);
        source = Utf16String::from_utf8_with_replacement_character(view(*contents));
    }

    if (source->utf16_view().starts_with(u"\ufeff"sv))
        source = Utf16String::from_utf16(source->utf16_view().substring_view(1));
    GC::Root metadata { TRY(JS::call(m_vm, m_commonjs_lexer.ptr(), JS::js_undefined(),
                                JS::PrimitiveString::create(m_vm, source.release_value())))
            .as_object() };
    GC::Root exports { TRY(metadata->get("exports"_utf16)).as_object() };
    GC::Root reexports { TRY(metadata->get("reexports"_utf16)).as_object() };
    std::vector<Utf16String> names;
    HashTable<Utf16String> seen;
    auto count = TRY(JS::length_of_array_like(m_vm, *exports));
    for (u64 i = 0; i < count; ++i) {
        auto name = TRY(exports->get(i)).as_string().utf16_string();
        if (seen.set(name) == AK::HashSetResult::InsertedNewEntry)
            names.push_back(name);
    }
    // Publish direct names first to break cycles; do not retain references across
    // recursion because insertion into the native unordered_map can rehash it.
    names_cache.emplace(identity, names);
    bool complete = false;
    ScopeGuard rollback([&] {
        if (!complete)
            names_cache.erase(identity);
    });
    count = TRY(JS::length_of_array_like(m_vm, *reexports));
    for (u64 i = 0; i < count; ++i) {
        auto request = TRY(reexports->get(i)).as_string().utf16_string();
        auto bytes = MUST(request.utf16_view().to_byte_string());
        auto resolved = resolve_require_hooked(string(bytes), filename);
        if (resolved.is_error())
            continue;
        auto target = resolved.release_value();
        if (!target.builtin.empty() || !target.host.empty() || target.path.extension() == ".json"
            || target.path.extension() == ".node")
            continue;
        if (TRY(is_es_module(target.path, true)))
            continue;
        auto nested = commonjs_export_names(target.path, depth + 1, analysis);
        if (nested.is_error())
            return nested.release_error();

        for (auto const& name : nested.release_value()) {
            if (seen.set(name) == AK::HashSetResult::InsertedNewEntry)
                names.push_back(name);
        }
    }

    names_cache[identity] = names;
    complete = true;
    return names;
}

JS::ThrowCompletionOr<JS::Value> ModuleLoader::commonjs_namespace_snapshot(
    std::filesystem::path const& filename, JS::Value names)
{
    if (!m_running_require_esm.empty() && m_running_commonjs.contains(path_string(filename)))
        return error("ERR_REQUIRE_CYCLE_MODULE",
            "Cannot import an evaluating CommonJS module from require(ESM)");

    GC::RootVector<JS::Value> values;
    values.append(TRY(load_commonjs(filename)));
    auto key = Utf16String::from_utf8_with_replacement_character(view(path_string(filename)));
    if (TRY(m_commonjs_esm_exports->has_own_property(key)))
        values[0] = TRY(m_commonjs_esm_exports->get(key));
    GC::Root list { TRY(names.to_object(m_vm)) };
    auto value = values[0];
    auto count = TRY(JS::length_of_array_like(m_vm, *list));
    for (u64 i = 0; i < count; ++i) {
        auto name = TRY(list->get(i)).as_string().utf16_string();
        GC::Root object { TRY(value.to_object(m_vm)) };
        auto own = TRY(object->internal_get_own_property(name));
        auto exported = JS::js_undefined();
        if (own.has_value()) {
            // Node deliberately swallows a getter's exception while retaining the
            // statically discovered namespace slot. Own-property traps still fail.
            auto result = object->get(name);
            if (!result.is_error())
                exported = result.release_value();
        }

        values.append(exported);
    }

    return JS::Array::create_from(m_realm, values);
}
}
