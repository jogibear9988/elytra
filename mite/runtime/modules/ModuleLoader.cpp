/**
 * Resolves and evaluates application ESM and CommonJS modules. Cache identity, package
 * conditions and filesystem paths are shared across both loaders; native builtin registration
 * stays realm-local.
 */

#include "modules/ModuleLoader.h"
#include "adapters/ModuleGraph.h"
#include "core/GCCaptures.h"
#include "modules/BuiltinNames.h"
#include "modules/ModulePaths.h"
#include "modules/ModuleSource.h"

#include <AK/CharacterTypes.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/ScopeGuard.h>
#include <AK/Utf16StringBuilder.h>
#include <AK/Utf8View.h>
#include <LibJS/Runtime/Array.h>
#include <LibJS/Runtime/Error.h>
#include <LibJS/Runtime/JSONObject.h>
#include <LibJS/Runtime/NativeFunction.h>
#include <LibJS/Runtime/PromiseCapability.h>
#include <LibJS/Script.h>
#include <LibJS/SyntheticModule.h>
#include <LibURL/Parser.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>

namespace Mite {
ModuleLoader::~ModuleLoader()
{
    revoke_native_captures();
}

void ModuleLoader::visit_capture_edges(GC::Cell::Visitor& visitor) const
{
    visitor.visit(m_realm);
    visitor.visit(m_promise_constructor.ptr());
    visitor.visit(m_process.ptr());
    visitor.visit(m_commonjs_cache.ptr());
    visitor.visit(m_commonjs_constructor.ptr());
    visitor.visit(m_filesystem_native.ptr());
    visitor.visit(m_main_module.ptr());
    visitor.visit(m_commonjs_bridge.ptr());
    visitor.visit(m_commonjs_lexer.ptr());
    visitor.visit(m_commonjs_esm_exports.ptr());
    visitor.visit(m_builtin_bridge.ptr());
    for (auto const& refresher : m_builtin_export_refreshers)
        visitor.visit(refresher.ptr());
    visitor.visit(m_host_bridge.ptr());
    visitor.visit(m_abort_hooks.ptr());
    visitor.visit(m_web_streams.ptr());
    visitor.visit(m_web_stream_state.ptr());
    visitor.visit(m_web_transport.ptr());
    visitor.visit(m_web_crypto.ptr());
    visitor.visit(m_clone_policy.ptr());
    visitor.visit(m_http_client_hooks.ptr());
    visitor.visit(m_tls_client_hooks.ptr());
    visitor.visit(m_resolve_hook_dispatcher.ptr());
    visitor.visit(m_load_hook_dispatcher.ptr());
    visitor.visit(m_promisify_state.ptr());
    for (auto const& entry : m_builtins)
        visitor.visit(entry.second.ptr());
    for (auto const& entry : m_modules)
        visitor.visit(entry.second.ptr());
    for (auto const& entry : m_transport_dependencies)
        visitor.visit(entry.second.ptr());
    for (auto const& entry : m_host_modules)
        visitor.visit(entry.second.exports.ptr());
}

namespace fs = std::filesystem;

GC_DEFINE_ALLOCATOR(ModuleSource);

void ModuleSource::visit_edges(GC::Cell::Visitor& visitor)
{
    Base::visit_edges(visitor);
    visitor.visit(require_facade_target);
}

using namespace ModulePaths;

URL::URL ModuleLoader::path_to_url(fs::path const& path)
{
    // Protect path characters which URL parsing would otherwise interpret as
    // delimiters, escapes, backslashes or stripped whitespace. Node's canonical
    // file URLs also encode tilde/brackets, unlike general URL path serialization.
    std::string encoded;
    auto utf8 = path.generic_u8string();
    for (unsigned char ch : utf8) {
        if (ch == '%' || ch == '#' || ch == '?' || ch == '~' || ch == '[' || ch == ']' || ch == '\\'
            || ch <= 0x20 || ch == 0x7f) {
            static constexpr char hex[] = "0123456789ABCDEF";
            encoded += '%';
            encoded += hex[ch >> 4];
            encoded += hex[ch & 15];
        } else {
            encoded += static_cast<char>(ch);
        }
    }

    if (encoded.empty() || encoded[0] != '/')
        encoded.insert(0, "/"); // Native Windows drive path.
    auto result = URL::Parser::basic_parse(view("file://" + encoded));
    VERIFY(result.has_value());
    return result.release_value();
}

JS::Completion ModuleLoader::error(char const* code, std::string const& message, bool type_error)
{
    auto text = Utf16String::from_utf8_with_replacement_character(view(message));
    GC::Ref<JS::Error> exception
        = type_error ? JS::TypeError::create(m_realm, text) : JS::Error::create(m_realm, text);
    exception->define_direct_property("code"_utf16,
        JS::PrimitiveString::create(m_vm, Utf16String::from_utf8(StringView(code, strlen(code)))),
        JS::default_attributes);
    return JS::throw_completion(exception);
}

ModuleLoader::ModuleLoader(JS::VM& vm, JS::Realm& realm, EventLoop& event_loop, fs::path entry_path,
    std::vector<std::string> require_preloads, std::vector<std::string> import_preloads)
    : m_require_preloads(std::move(require_preloads))
    , m_import_preloads(std::move(import_preloads))
    , m_vm(vm)
    , m_realm(realm)
    , m_event_loop(event_loop)
    , m_entry_path(std::move(entry_path))
    , m_entry_url(string(path_to_url(m_entry_path).serialize()))
    , m_promise_constructor(
          realm.global_object().get_without_side_effects("Promise"_utf16).as_object())
    , m_process(realm.global_object().get_without_side_effects("process"_utf16).as_object())
    , m_commonjs_cache(JS::Object::create(realm, nullptr))
    , m_commonjs_esm_exports(JS::Object::create(realm, nullptr))
    , m_promisify_state(JS::Object::create(realm, nullptr))
{
    m_vm.host_load_imported_module = [this](JS::ImportedModuleReferrer referrer,
                                         JS::ModuleRequest const& request, GC::Ptr<GC::Cell>,
                                         JS::ImportedModulePayload payload) {
        auto load_request = [&]() -> JS::ThrowCompletionOr<GC::Ref<JS::Module>> {
            auto bytes = MUST(request.module_specifier.view().to_byte_string());
            if (bytes == "mite:internal/require-namespace"sv && request.attributes.is_empty()) {
                auto source
                    = referrer.visit([](auto const& record) { return record->host_defined(); });
                if (source && source->class_name() == "ModuleSource"sv) {
                    if (auto target
                        = static_cast<ModuleSource*>(source.ptr())->require_facade_target)
                        return *target;
                }
            }

            if (bytes == "mite:internal/cjs"sv) {
                bool shim = referrer.visit(
                    [&](auto const& record) { return m_commonjs_shims.contains(record.ptr()); });
                if (shim && request.attributes.is_empty())
                    return *m_commonjs_bridge;
            }

            if (bytes == "mite:internal/host"sv) {
                bool shim = referrer.visit(
                    [&](auto const& record) { return m_host_shims.contains(record.ptr()); });
                if (shim && request.attributes.is_empty())
                    return *m_host_bridge;
            }

            if (bytes == "mite:internal/builtin"sv) {
                bool shim = referrer.visit(
                    [&](auto const& record) { return m_builtin_shims.contains(record.ptr()); });
                if (shim && request.attributes.is_empty())
                    return *m_builtin_bridge;
            }

            GC::Root attributes { JS::Object::create(m_realm, nullptr) };
            for (auto const& attribute : request.attributes)
                attributes->define_direct_property(attribute.key,
                    JS::PrimitiveString::create(m_vm, attribute.value), JS::default_attributes);
            auto parent = referrer_url(referrer);
            GC::Root<JS::Object> hook_result;
            auto result = TRY(run_resolve_hooks(string(bytes), parent, false, attributes.ptr()));
            if (result.is_object())
                hook_result = &result.as_object();
            Optional<Utf16String> format_hint;
            bool virtual_file = false;
            auto url = hook_result
                ? TRY(hook_result_url(*hook_result, parent, &format_hint, &virtual_file))
                : TRY(resolve(string(bytes), parent));
            if (hook_result) {
                auto changed = TRY(hook_result->get("importAttributes"_utf16));
                if (!changed.is_undefined()) {
                    if (!changed.is_object())
                        return error("ERR_INVALID_ARG_TYPE",
                            "Hook importAttributes must be an object", true);
                    attributes = &changed.as_object();
                }
            }

            auto keys = TRY(attributes->internal_own_property_keys());
            bool json_type = false;
            for (auto const& key : keys) {
                if (!key.is_string())
                    return error(
                        "ERR_IMPORT_ATTRIBUTE_UNSUPPORTED", "Unsupported import attribute", true);
                auto value = TRY(attributes->get(TRY(JS::PropertyKey::from_value(m_vm, key))));
                if (key.as_string().utf16_string_view() != "type"_utf16 || !value.is_string()
                    || value.as_string().utf16_string_view() != "json"_utf16)
                    return error(
                        "ERR_IMPORT_ATTRIBUTE_UNSUPPORTED", "Unsupported import attribute", true);
                json_type = true;
            }

            bool json_file = url.scheme() == "data"sv
                ? TRY(data_module(url)).format == DataModule::Format::Json
                : url.scheme() == "file"sv && url_path(url).extension() == ".json";
            if (json_file && !json_type)
                return error(
                    "ERR_IMPORT_ATTRIBUTE_MISSING", "JSON modules require type: json", true);
            if (!json_file && json_type)
                return error(
                    "ERR_IMPORT_ATTRIBUTE_TYPE_INCOMPATIBLE", "Module is not of type json", true);
            return load(url, false, attributes.ptr(), std::move(format_hint), false, virtual_file);
        };

        auto result = load_request();
        JS::finish_loading_imported_module(referrer, request, payload, result);
    };

    m_vm.host_get_import_meta_properties = [this](JS::SourceTextModule& module) {
        GC::RootHashMap<JS::PropertyKey, JS::Value> properties;
        auto* source = static_cast<ModuleSource*>(module.host_defined().ptr());
        VERIFY(source);
        auto url = URL::Parser::basic_parse(view(source->url));
        VERIFY(url.has_value());
        auto add = [&](JS::PropertyKey const& name, std::string const& value) {
            properties.set(name,
                JS::PrimitiveString::create(
                    m_vm, Utf16String::from_utf8_with_replacement_character(view(value))));
        };

        add("url"_utf16, source->url);
        if (url->scheme() == "file"sv) {
            auto path = url_path(*url);
            add("filename"_utf16, path_string(path));
            add("dirname"_utf16, path_string(path.parent_path()));
        }

        auto resolve_meta = JS::NativeFunction::create(m_realm,
            GC::create_function(m_vm.heap(), GC::captures(native_reference(*this), source->url),
                [](auto& captured_self, auto const& parent,
                    JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                    auto& loader = captured_self.get();
                    auto text = TRY(vm.argument(0).to_utf16_string(vm));
                    auto specifier = string(text.to_well_formed_utf8());
                    auto purpose = ResolutionPurpose::Metadata;
                    GC::Root attributes { JS::Object::create(loader.m_realm, nullptr) };
                    auto hook = TRY(loader.run_resolve_hooks(
                        specifier, parent, false, attributes.ptr(), nullptr, purpose));
                    if (hook.is_object()) {
                        GC::Root result { hook.as_object() };
                        auto url = TRY(result->get("url"_utf16));
                        if (!url.is_string())
                            return loader.error("ERR_INVALID_RETURN_PROPERTY_VALUE",
                                "Resolve hook url must be a string", true);
                        // An explicit metadata hook result is returned verbatim.
                        // Actual imports still validate and load their targets.
                        return url;
                    }

                    auto resolved = TRY(loader.resolve(specifier, parent, nullptr, purpose));
                    return JS::PrimitiveString::create(
                        vm, Utf16String::from_utf8(resolved.serialize()));
                }),
            1, "resolve"_utf16);
        properties.set("resolve"_utf16, resolve_meta.ptr());
        properties.set("main"_utf16, JS::Value(&module == m_main_es_module.ptr()));
        return properties;
    };
}

JS::ThrowCompletionOr<GC::Ref<JS::Promise>> ModuleLoader::run_import_preloads(
    JS::NativeFunction& on_ready)
{
    std::error_code ec;
    auto directory = fs::current_path(ec);
    if (ec)
        return error("ERR_MODULE_NOT_FOUND", "Cannot resolve the startup working directory");

    // Anchor the entire sequence to the same working directory. Hand module
    // names across as values, and use the ordinary dynamic import machinery.
    auto parent = string(path_to_url(directory).serialize());
    if (!parent.ends_with('/'))
        parent += '/';
    GC::Root metadata { m_vm.heap().allocate<ModuleSource>(parent) };
    auto script
        = MUST(JS::Script::parse(u"(async (requests) => {"
                                 u"    for (let index = 0; index < requests.length; ++index)"
                                 u"        await import(requests[index]);"
                                 u"})"_utf16,
            m_realm, "internal/preload"sv, {}, metadata.ptr()));
    auto preload = GC::make_root(TRY(m_vm.run(*script)));
    GC::RootVector<JS::Value> requests;
    for (auto const& request : m_import_preloads) {
        requests.append(JS::PrimitiveString::create(
            m_vm, Utf16String::from_utf8_with_replacement_character(view(request))));
    }

    auto pending = GC::make_root(TRY(JS::call(
        m_vm, preload.value(), JS::js_undefined(), JS::Array::create_from(m_realm, requests))));
    GC::Root completion { TRY(JS::new_promise_capability(m_vm, m_promise_constructor.ptr())) };
    static_cast<JS::Promise&>(pending.value().as_object())
        .perform_then(&on_ready, JS::js_undefined(), completion.ptr());
    return static_cast<JS::Promise&>(*completion->promise());
}

JS::ThrowCompletionOr<JS::Value> ModuleLoader::run_eval(std::string const& source)
{
    GC::Root metadata { m_vm.heap().allocate<ModuleSource>(m_entry_url) };
    auto text = Utf16String::from_utf8_with_replacement_character(view(source));
    auto parsed = JS::Script::parse(text, m_realm, "[eval]"sv, {}, metadata.ptr());
    if (parsed.is_error())
        return m_vm.throw_completion<JS::SyntaxError>(parsed.error().first().to_utf16_string());
    return m_vm.run(*parsed.release_value());
}

JS::ThrowCompletionOr<ModuleLoader::InlineEvaluation> ModuleLoader::run_cli_eval(
    std::string const& source, bool detect_module, bool print_completion)
{
    auto label = path_string(m_entry_path.filename());
    GC::Root metadata { m_vm.heap().allocate<ModuleSource>(m_entry_url) };
    auto text = Utf16String::from_utf8_with_replacement_character(view(source));
    auto parsed = JS::Script::parse(text, m_realm, view(label), {}, metadata.ptr());
    if (parsed.is_error()) {
        if (detect_module) {
            auto module = parse_module_eval(source);
            if (!module.is_error()) {
                if (print_completion)
                    return error(
                        "ERR_EVAL_ESM_CANNOT_PRINT", "--print cannot be used with ESM input");
                // Node's syntax-detected inline module has no main-module marker.
                return InlineEvaluation { TRY(evaluate_entry(module.release_value(), false)) };
            }
        }

        return m_vm.throw_completion<JS::SyntaxError>(parsed.error().first().to_utf16_string());
    }

    // Only application eval receives these globals. Trusted host factories
    // continue to use run_eval without changing the enclosing realm.
    GC::Root script { parsed.release_value() };
    GC::Root module { TRY(make_commonjs_module(m_entry_path, nullptr, false)) };
    auto label_value = JS::PrimitiveString::create(
        m_vm, Utf16String::from_utf8_with_replacement_character(view(label)));
    module->define_direct_property("id"_utf16, label_value, JS::default_attributes);
    module->define_direct_property("parent"_utf16, JS::js_undefined(), JS::default_attributes);
    auto& global = m_realm.global_object();
    global.define_direct_property("module"_utf16, module.ptr(), JS::default_attributes);
    global.define_direct_property(
        "exports"_utf16, TRY(module->get("exports"_utf16)), JS::default_attributes);
    global.define_direct_property("__filename"_utf16, label_value, JS::default_attributes);
    global.define_direct_property(
        "__dirname"_utf16, JS::PrimitiveString::create(m_vm, "."_utf16), JS::default_attributes);
    global.define_direct_property(
        "require"_utf16, make_require(m_entry_path, *module), JS::default_attributes);
    return InlineEvaluation { TRY(m_vm.run(*script)) };
}

std::string ModuleLoader::referrer_url(JS::ImportedModuleReferrer const& referrer) const
{
    return referrer.visit([&](auto const& record) {
        auto metadata = record->host_defined();
        if (metadata && metadata->class_name() == "ModuleSource"sv)
            return static_cast<ModuleSource*>(metadata.ptr())->url;
        return m_entry_url;
    });
}

std::optional<std::string> ModuleLoader::read_module_source(fs::path const& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return {};
    std::string source(std::istreambuf_iterator<char>(input), {});
    if (input.bad())
        return {};
    return source;
}

static Utf16String json_module_text(Utf16String text)
{
    if (text.utf16_view().starts_with(u"\ufeff"sv))
        return Utf16String::from_utf16(text.utf16_view().substring_view(1));
    return text;
}

static Utf16String commonjs_source(std::string_view source)
{
    if (source.starts_with("\xef\xbb\xbf"))
        source.remove_prefix(3);

    std::string wrapped = "(function(exports, require, module, __filename, __dirname) {\n";
    if (source.starts_with("#!")) {
        auto end = source.find('\n');
        source.remove_prefix(end == std::string_view::npos ? source.size() : end);
    }

    wrapped += source;
    wrapped += "\n})";
    return Utf16String::from_utf8_with_replacement_character(view(wrapped));
}

static Utf16String commonjs_source(Utf16View source)
{
    if (source.starts_with(u"\ufeff"sv))
        source = source.substring_view(1);
    if (source.starts_with(u"#!"sv)) {
        auto end = source.find_code_unit_offset(u'\n');
        source = source.substring_view(end.value_or(source.length_in_code_units()));
    }

    Utf16StringBuilder wrapped;
    wrapped.append(u"(function(exports, require, module, __filename, __dirname) {\n"sv);
    wrapped.append(source);
    wrapped.append(u"\n})"sv);
    return wrapped.to_string();
}

static bool parses_as_module(std::string const& source, JS::Realm& realm, StringView filename)
{
    auto text = Utf16String::from_utf8_with_replacement_character(view(source));
    return !JS::SourceTextModule::parse(text, realm, filename).is_error();
}

static bool detects_es_module(std::string const& source, JS::Realm& realm, StringView filename)
{
    // Use the ordinary wrapper grammar, including its lexical bindings.
    // Neither parse runs user code, and invalid input keeps its CommonJS error.
    return JS::Script::parse(commonjs_source(source), realm, filename).is_error()
        && parses_as_module(source, realm, filename);
}

JS::ThrowCompletionOr<Optional<bool>> ModuleLoader::explicit_es_module(
    fs::path const& path, bool require)
{
    std::error_code canonical_error;
    auto actual_path = real_path(path, canonical_error);
    if (canonical_error)
        actual_path = path;
    auto extension = actual_path.extension();
    if (extension == ".mjs")
        return Optional<bool> { true };
    if (extension == ".cjs")
        return Optional<bool> { false };
    // require uses the CommonJS analyzer for extensionless files, even in a
    // typed package. Ordinary ESM imports and entry selection honor that type.
    if (require && extension.empty())
        return Optional<bool> {};
    auto directory = actual_path.parent_path();
    while (!directory.empty() && directory.filename() != "node_modules") {
        auto config = TRY(read_package(directory));
        if (config.has_value()) {
            auto type = config->as_object().get_string("type"sv);
            if (type.has_value() && *type == "module"sv)
                return Optional<bool> { true };
            if (type.has_value() && *type == "commonjs"sv)
                return Optional<bool> { false };
            break;
        }

        auto parent = directory.parent_path();
        if (parent == directory)
            break;
        directory = parent;
    }

    if (extension != ".js" && !extension.empty())
        return Optional<bool> { false };
    return Optional<bool> {};
}

JS::ThrowCompletionOr<bool> ModuleLoader::is_es_module(fs::path const& path, bool require)
{
    auto type = TRY(explicit_es_module(path, require));
    if (type.has_value())
        return *type;
    auto source = read_module_source(path);
    return source.has_value() && detects_es_module(*source, m_realm, view(path_string(path)));
}

JS::ThrowCompletionOr<URL::URL> ModuleLoader::resolve(std::string const& specifier,
    std::string const& referrer, std::vector<std::string> const* conditions,
    ResolutionPurpose purpose, bool* virtual_file)
{
    auto metadata = purpose == ResolutionPurpose::Metadata;
    auto manifest = purpose == ResolutionPurpose::PackageManifest;
    // Explicit Mite extension; it neither impersonates a Node builtin nor loads
    // arbitrary names from the private host URL namespace.
    if (specifier == "mite:policy-watcher")
        return URL::Parser::basic_parse("mite-host:mite-policy-watcher"sv).release_value();
    if (specifier == "mite:fs-copyfile")
        return URL::Parser::basic_parse("mite-host:mite-fs-copyfile"sv).release_value();
    if (specifier == "mite:sqlite")
        return URL::Parser::basic_parse("mite-host:mite-sqlite"sv).release_value();
    if (specifier == "mite:native-keymap")
        return URL::Parser::basic_parse("mite-host:mite-native-keymap"sv).release_value();
    if (specifier == "mite:pty")
        return URL::Parser::basic_parse("mite-host:mite-pty"sv).release_value();
    if (specifier.starts_with("mite-host:"))
        return error("ERR_UNSUPPORTED_ESM_URL_SCHEME", "Host module URLs are internal");
    if (!specifier.starts_with("node:") && bare_builtin(specifier))
        return URL::Parser::basic_parse(view("node:" + specifier)).release_value();
    auto base = URL::Parser::basic_parse(view(referrer));
    VERIFY(base.has_value());
    bool relative
        = specifier.starts_with("./") || specifier.starts_with("../") || specifier.starts_with("/");
    if ((metadata || manifest) && (specifier == "." || specifier == ".."))
        relative = true;
    if ((metadata || manifest) && specifier.empty())
        return error("ERR_MODULE_NOT_FOUND", "Cannot find an empty module specifier");
    auto url = relative ? URL::Parser::basic_parse(view(specifier), *base)
                        : URL::Parser::basic_parse(view(specifier));
    if (!url.has_value()) {
        if (base->scheme() != "file"sv)
            return error("ERR_UNSUPPORTED_RESOLVE_REQUEST",
                "Relative and package imports require a file module parent", true);
        url = TRY(resolve_package(specifier, url_path(*base), false, 0, conditions));
    }

    // Metadata may describe resources whose protocols or formats this loader does not execute.
    if ((metadata || manifest) && url->scheme() != "file"sv)
        return url.release_value();

    if (url->scheme() == "node"sv || url->scheme() == "mite-host"sv)
        return url.release_value();
    if (url->scheme() == "data"sv) {
        (void)TRY(data_module(*url));
        return url.release_value();
    }

    if (url->scheme() != "file"sv)
        return error("ERR_UNSUPPORTED_ESM_URL_SCHEME",
            "Unsupported module URL scheme: " + string(url->scheme()));
    if (!url->serialized_host().is_empty())
#ifdef _WIN32
        return error("ERR_MITE_UNSUPPORTED_API", "UNC file module URLs are not implemented");
#else
        return error("ERR_INVALID_FILE_URL_HOST",
            "Only local file module URLs are currently supported", true);
#endif
    auto encoded_path = url->serialize_path();
    if (encoded_path.contains("%2f"sv, CaseSensitivity::CaseInsensitive)
        || encoded_path.contains("%5c"sv, CaseSensitivity::CaseInsensitive))
        return error("ERR_INVALID_MODULE_SPECIFIER",
            "Encoded path separators are not allowed in module URLs", true);
    auto bytes = url->file_path();
    if (metadata || manifest || virtual_file) {
        for (size_t index = 0; index < encoded_path.length(); ++index) {
            if (encoded_path[index] == '%'
                && (index + 2 >= encoded_path.length()
                    || !is_ascii_hex_digit(encoded_path[index + 1])
                    || !is_ascii_hex_digit(encoded_path[index + 2])))
                return m_vm.throw_completion<JS::URIError>("Malformed module URL"_utf16);
        }

        if (!Utf8View { bytes }.validate())
            return m_vm.throw_completion<JS::URIError>("Malformed module URL"_utf16);
        if (metadata && bytes.contains('\0'))
            return url.release_value();
    }

    if (bytes.contains('\0'))
        return error("ERR_INVALID_ARG_VALUE", "Module paths must not contain null bytes", true);
#ifdef _WIN32
    if (bytes.length() < 2
        || !((bytes[0] >= 'A' && bytes[0] <= 'Z') || (bytes[0] >= 'a' && bytes[0] <= 'z'))
        || bytes[1] != ':')
        return error(
            "ERR_INVALID_FILE_URL_PATH", "File module URL must contain a Windows drive", true);
#endif
    auto path = url_path(*url);
    std::error_code filesystem_error;
    auto status = fs::status(path, filesystem_error);
    if (metadata && (filesystem_error || !fs::is_regular_file(status)))
        return url.release_value();
    if (manifest && fs::is_directory(status))
        return url.release_value();
    if (virtual_file
        && (filesystem_error == std::errc::no_such_file_or_directory
            || (!filesystem_error && status.type() == fs::file_type::not_found))) {
        // A trusted short-circuit resolver and a later source hook jointly own
        // this identity. The URL passed ordinary local-file admission checks.
        *virtual_file = true;
        return url.release_value();
    }

    if (fs::is_directory(status))
        return error("ERR_UNSUPPORTED_DIR_IMPORT",
            "Directory import is not supported: " + path_string(path));
    if (filesystem_error || !fs::is_regular_file(status))
        return error("ERR_MODULE_NOT_FOUND", "Cannot find module: " + path_string(path));
    auto canonical = real_path(path, filesystem_error);
    if (filesystem_error)
        return error("ERR_MODULE_NOT_FOUND", "Cannot resolve module path: " + path_string(path));
    auto canonical_url = path_to_url(canonical);
    canonical_url.set_query(url->query());
    canonical_url.set_fragment(url->fragment());
    return canonical_url;
}

JS::ThrowCompletionOr<DataModule::Result> ModuleLoader::data_module(
    URL::URL const& url, bool decode)
{
    auto result = DataModule::inspect(url, decode);
    switch (result.failure) {
    case DataModule::Failure::None:
        return result;
    case DataModule::Failure::Limit:
        return error(
            "ERR_MITE_DATA_MODULE_LIMIT", "Data module exceeds its bounded source/URL budget");
    case DataModule::Failure::InvalidURL:
        return error("ERR_INVALID_URL", "Invalid data module URL", true);
    case DataModule::Failure::UnknownFormat:
        return error("ERR_UNKNOWN_MODULE_FORMAT", "Unsupported data module MIME type");
    case DataModule::Failure::UnsupportedWasm:
        return error("ERR_MITE_UNSUPPORTED_API", "WebAssembly data modules are not implemented");
    }

    VERIFY_NOT_REACHED();
}

bool ModuleLoader::is_standard_module_extension(fs::path const& extension)
{
    return extension.empty() || extension == ".mjs" || extension == ".js" || extension == ".cjs"
        || extension == ".json";
}

JS::ThrowCompletionOr<GC::Ref<JS::Module>> ModuleLoader::load(URL::URL const& url, bool require_esm,
    JS::Value import_attributes, Optional<Utf16String> format_hint, bool from_require,
    bool virtual_file)
{
    auto identity = string(url.serialize());
    if (auto found = m_modules.find(identity); found != m_modules.end()) {
        if (require_esm && m_commonjs_shims.contains(found->second.ptr()))
            return error("ERR_REQUIRE_CYCLE_MODULE",
                "Cannot require an ES module through its CommonJS import");
        return *found->second;
    }

    if (m_loads_in_progress.contains(identity))
        return error("ERR_MITE_LOAD_HOOK_REENTRY", "Recursive module load hook: " + identity);
    if (url.scheme() == "node"sv)
        return builtin_module(identity.substr(5));
    if (url.scheme() == "mite-host"sv)
        return host_module(identity.substr(10));
    if (url.scheme() == "data"sv) {
        if (m_data_module_count >= DataModule::module_limit)
            return error("ERR_MITE_DATA_MODULE_LIMIT", "Data module record budget exceeded");
        auto data = TRY(data_module(url, true));
        bool is_json = data.format == DataModule::Format::Json;
        auto raw_size = data.source.size();
        Utf16String text;
        if (m_load_hook_dispatcher && import_attributes.is_object()) {
            text = TRY(run_load_hooks(identity, is_json ? "json"sv : "module"sv, import_attributes,
                std::move(data.source),
                { .format_hint = LoadHookOptions::Hint::Unspecified,
                    .explicit_hint = format_hint,
                    .source_byte_limit = DataModule::source_limit }));
        } else {
            text = Utf16String::from_utf8_with_replacement_character(view(data.source));
        }

        // Charge both native identity copies and the larger of the original
        // byte bound and actual transformed UTF-16 storage. A hook can load
        // other data modules, so check the live budget after it returns.
        auto retained = identity.size() * 2 + std::max(raw_size, text.length_in_code_units()) * 2;
        if (m_data_module_count >= DataModule::module_limit
            || retained > DataModule::retained_limit - m_data_module_bytes)
            return error("ERR_MITE_DATA_MODULE_LIMIT", "Data module cache budget exceeded");
        if (is_json)
            text = json_module_text(std::move(text));
        auto parse = [&]() -> JS::ThrowCompletionOr<GC::Ref<JS::Module>> {
            if (is_json)
                return TRY(JS::parse_json_module(m_realm, text, ByteString(view(identity))));
            GC::Root metadata { m_vm.heap().allocate<ModuleSource>(identity) };
            auto parsed
                = JS::SourceTextModule::parse(text, m_realm, view(identity), {}, metadata.ptr());
            if (parsed.is_error())
                return m_vm.throw_completion<JS::SyntaxError>(
                    parsed.error().first().to_utf16_string());
            return parsed.release_value();
        };

        auto module = TRY(parse());
        m_modules.emplace(identity, GC::Root<JS::Module> { module.ptr() });
        m_data_module_bytes += retained;
        ++m_data_module_count;
        return module;
    }

    auto path = url_path(url);
    auto extension = path.extension();
    bool unknown_extension = !is_standard_module_extension(extension);
    if (virtual_file && !m_load_hook_dispatcher)
        return error("ERR_MODULE_NOT_FOUND", "Missing load hook for virtual module: " + identity);
    if (unknown_extension
        && (!m_load_hook_dispatcher || !import_attributes.is_object() || extension == ".node"))
        return error("ERR_UNKNOWN_FILE_EXTENSION",
            "Unknown module file extension: " + path_string(extension), true);
    std::optional<std::string> source;
    bool commonjs = false;
    if (extension != ".json" && !require_esm && !unknown_extension && !virtual_file) {
        auto type = TRY(explicit_es_module(path));
        if (type.has_value()) {
            commonjs = !*type;
        } else {
            source = read_module_source(path);
            if (!source.has_value())
                return error("ERR_MODULE_NOT_FOUND", "Cannot read module: " + path_string(path));
            commonjs = !detects_es_module(*source, m_realm, view(path_string(path)));
        }
    }

    if (commonjs) {
        if (!m_commonjs_bridge) {
            auto bridge = JS::NativeFunction::create(m_realm,
                GC::create_function(m_realm.vm().heap(), GC::captures(native_reference(*this)),
                    [](auto& captured_self, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                        auto* self = &captured_self.get();

                        if (!vm.argument(0).is_string())
                            return self->error(
                                "ERR_INVALID_ARG_TYPE", "Module filename must be a string", true);
                        auto bytes
                            = MUST(vm.argument(0).as_string().utf16_string_view().to_byte_string());
                        auto name = std::u8string(
                            reinterpret_cast<char8_t const*>(bytes.characters()), bytes.length());
                        // The immutable shim identifies its own source snapshot.
                        // Move it into this synchronous evaluation and restore the
                        // surrounding graph even if a nested load throws.
                        std::unique_ptr<CommonJSLoadSources> prepared;
                        auto previous = self->m_prepared_commonjs_sources;
                        ScopeGuard restore = [&] { self->m_prepared_commonjs_sources = previous; };
                        if (vm.argument(2).is_string()) {
                            auto identity = string(
                                vm.argument(2).as_string().utf16_string().to_well_formed_utf8());
                            auto module = self->m_modules.find(identity);
                            VERIFY(module != self->m_modules.end());
                            auto* metadata
                                = static_cast<ModuleSource*>(module->second->host_defined().ptr());
                            prepared = std::move(metadata->commonjs_sources);
                            self->m_prepared_commonjs_sources = prepared.get();
                        }

                        return self->commonjs_namespace_snapshot(fs::path(name), vm.argument(1));
                    }),
                3, "loadCommonJS"_utf16);
            m_commonjs_bridge = JS::SyntheticModule::create_default_export_synthetic_module(
                m_realm, bridge, "mite:internal/cjs")
                                    .ptr();
        }

        std::optional<CommonJSAnalysis> analysis;
        if (m_load_hook_dispatcher && import_attributes.is_object()) {
            analysis.emplace();
            auto hint = source.has_value() && !format_hint.has_value()
                ? LoadHookOptions::Hint::Ambiguous
                : LoadHookOptions::Hint::Resolved;
            auto transformed = TRY(run_load_hooks(
                identity, "commonjs"sv, import_attributes, source, { .format_hint = hint }));
            analysis->sources.emplace(path_string(path), std::move(transformed));
        }

        auto scanned_names = commonjs_export_names(path, 0, analysis ? &*analysis : nullptr);
        std::vector<Utf16String> names;
        if (scanned_names.is_error()) {
            auto exception = scanned_names.error().value();
            auto code = exception.is_object()
                ? exception.as_object().get_without_side_effects("code"_utf16)
                : JS::js_undefined();
            if (!extension.empty() || !code.is_string()
                || code.as_string().utf16_string_view() != "ERR_LEXER_ESM_SYNTAX"_utf16)
                return scanned_names.release_error();

            GC::RootVector<JS::Value> retained;
            retained.append(exception);
            if (!TRY(is_es_module(path, true)))
                return scanned_names.release_error();
            // The import owns a CommonJS shim even when its extensionless
            // source would select ESM through require. Evaluation reports
            // the conflict through the same cached module record.
        } else {
            names = scanned_names.release_value();
        }

        // Resolve hooks can start another import while source analysis is active.
        // Reuse its canonical record instead of publishing two records for one URL.
        if (auto found = m_modules.find(identity); found != m_modules.end())
            return *found->second;
        auto quoted = AK::JsonValue(view(path_string(path))).serialized();
        std::string list = "[";
        std::string declarations;
        std::string exports = "value as default, value as 'module.exports'";
        size_t index = 0;
        for (auto const& name : names) {
            if (name == "default"_utf16 || name == "module.exports"_utf16)
                continue;
            auto quoted_name = quote_export_name(name);
            if (index)
                list += ',';
            list += quoted_name;
            auto binding = "named" + std::to_string(index);
            declarations += "const " + binding + " = snapshot[" + std::to_string(index + 1) + "];";
            exports += ", " + binding + " as " + quoted_name;
            ++index;
        }

        list += ']';
        auto plan = analysis ? AK::JsonValue(view(identity)).serialized() : "undefined"_string;
        auto shim = MUST(String::formatted(
            "import load from 'mite:internal/cjs'; const snapshot = load({}, {}, {}); "
            "const value = snapshot[0]; {} export {{{}}};",
            quoted, view(list), plan, view(declarations), view(exports)));
        GC::Root metadata { m_vm.heap().allocate<ModuleSource>(identity) };
        if (analysis)
            metadata->commonjs_sources
                = std::make_unique<CommonJSLoadSources>(std::move(analysis->sources));
        auto parsed = JS::SourceTextModule::parse(
            Utf16String::from_utf8(shim), m_realm, view(identity), {}, metadata.ptr());
        VERIFY(!parsed.is_error());
        auto module = parsed.release_value();
        m_modules.emplace(identity, GC::Root<JS::Module> { module.ptr() });
        m_commonjs_shims.insert(module.ptr());
        return module;
    }

    bool is_json = extension == ".json";
    Utf16String text;
    if (m_load_hook_dispatcher && (import_attributes.is_object() || from_require)) {
        auto hint = LoadHookOptions::Hint::Resolved;
        if (virtual_file || unknown_extension)
            hint = LoadHookOptions::Hint::Unspecified;
        else if ((source.has_value() || require_esm) && !format_hint.has_value())
            hint = from_require ? LoadHookOptions::Hint::Unspecified
                                : LoadHookOptions::Hint::Ambiguous;
        text = TRY(
            run_load_hooks(identity, is_json ? "json"sv : "module"sv, import_attributes, source,
                { .format_hint = hint,
                    .explicit_hint = format_hint,
                    .from_require = from_require,
                    .unknown_extension = unknown_extension }));
    } else {
        if (!source.has_value())
            source = read_module_source(path);
        if (!source.has_value())
            return error("ERR_MODULE_NOT_FOUND", "Cannot read module: " + path_string(path));
        text = Utf16String::from_utf8_with_replacement_character(view(*source));
    }

    auto parse_source = [&]() -> JS::ThrowCompletionOr<GC::Ref<JS::Module>> {
        if (is_json) {
            if (!url.query().has_value() && !url.fragment().has_value()) {
                // Both loaders share unqualified JSON through require.cache.
                // Give CommonJS the imported source without running the hook twice.
                auto value = TRY(load_commonjs(path, nullptr, false, &text));
                return JS::SyntheticModule::create_default_export_synthetic_module(
                    m_realm, value, ByteString(view(identity)));
            }

            return TRY(JS::parse_json_module(
                m_realm, json_module_text(std::move(text)), ByteString(view(identity))));
        }

        GC::Root metadata { m_vm.heap().allocate<ModuleSource>(identity) };
        auto parsed
            = JS::SourceTextModule::parse(text, m_realm, view(identity), {}, metadata.ptr());
        if (parsed.is_error())
            return m_vm.throw_completion<JS::SyntaxError>(parsed.error().first().to_utf16_string());
        return parsed.release_value();
    };

    auto module = TRY(parse_source());
    m_modules.emplace(identity, GC::Root<JS::Module> { module.ptr() });
    return module;
}

JS::ThrowCompletionOr<GC::Ref<JS::Promise>> ModuleLoader::run_entry()
{
    auto url = TRY(resolve(m_entry_url, m_entry_url));
    m_entry_url = string(url.serialize());
    GC::Root<JS::Object> attributes;
    if (m_load_hook_dispatcher)
        attributes = JS::Object::create(m_realm, nullptr);
    return evaluate_entry(
        TRY(load(url, false, attributes ? JS::Value(attributes.ptr()) : JS::js_undefined())));
}

JS::ThrowCompletionOr<GC::Ref<JS::Promise>> ModuleLoader::run_module_eval(std::string const& source)
{
    auto parsed = parse_module_eval(source);
    if (parsed.is_error())
        return m_vm.throw_completion<JS::SyntaxError>(parsed.error().first().to_utf16_string());
    return evaluate_entry(parsed.release_value());
}

Result<GC::Ref<JS::SourceTextModule>, Vector<JS::ParserError>> ModuleLoader::parse_module_eval(
    std::string const& source)
{
    // A real file can have this same name. The in-memory entry is never
    // inserted into the file cache or read from disk.
    m_entry_url = string(path_to_url(m_entry_path.parent_path()).serialize());
    if (!m_entry_url.ends_with('/'))
        m_entry_url += '/';
    m_entry_url += "[eval1]";
    GC::Root metadata { m_vm.heap().allocate<ModuleSource>(m_entry_url) };
    auto text = Utf16String::from_utf8_with_replacement_character(view(source));
    return JS::SourceTextModule::parse(text, m_realm, view(m_entry_url), {}, metadata.ptr());
}

JS::ThrowCompletionOr<GC::Ref<JS::Promise>> ModuleLoader::evaluate_entry(
    GC::Ref<JS::Module> module, bool main)
{
    GC::Root entry { module };
    if (main)
        m_main_es_module = module.ptr();
    GC::Root loading { entry->load_requested_modules(nullptr).promise() };
    auto result = TRY(JS::new_promise_capability(m_vm, m_promise_constructor.ptr()));
    GC::Root result_root { result };
    auto execute = JS::NativeFunction::create(m_realm,
        GC::create_function(m_realm.vm().heap(), GC::captures(module),
            [](auto& module, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                TRY(module->link(vm));
                auto evaluation = TRY(module->evaluate(vm));
                return evaluation->promise();
            }),
        0, "evaluateEntry"_utf16);
    static_cast<JS::Promise&>(*loading).perform_then(execute, JS::js_undefined(), result);
    return static_cast<JS::Promise&>(*result->promise());
}

static GC::Ref<JS::PrimitiveString> js_string(JS::VM& vm, std::string const& text)
{
    return JS::PrimitiveString::create(
        vm, Utf16String::from_utf8_with_replacement_character(view(text)));
}

JS::ThrowCompletionOr<Optional<AK::JsonValue>> ModuleLoader::read_package(fs::path const& directory)
{
    auto file = directory / "package.json";
    std::error_code ec;
    if (!fs::exists(file, ec) && !ec)
        return Optional<AK::JsonValue> {};
    if (ec)
        return error("ERR_INVALID_PACKAGE_CONFIG", "Cannot inspect " + path_string(file));
    std::ifstream input(file, std::ios::binary);
    if (!input)
        return error("ERR_INVALID_PACKAGE_CONFIG", "Cannot read " + path_string(file));
    std::string source(std::istreambuf_iterator<char>(input), {});
    auto parsed = AK::JsonValue::from_string(view(source));
    if (input.bad() || parsed.is_error() || !parsed.value().is_object())
        return error("ERR_INVALID_PACKAGE_CONFIG", "Invalid package config " + path_string(file));
    return Optional<AK::JsonValue> { parsed.release_value() };
}

JS::ThrowCompletionOr<Optional<fs::path>> ModuleLoader::legacy_path(fs::path const& candidate)
{
    auto file = [](fs::path const& path) -> Optional<fs::path> {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec))
            return {};
        auto canonical = real_path(path, ec);
        if (ec)
            return {};
        return canonical;
    };

    auto with_extensions = [&](fs::path const& path) -> Optional<fs::path> {
        if (auto found = file(path); found.has_value())
            return found;
        for (auto extension : { ".js", ".json", ".node" }) {
            auto extended = path;
            extended += extension;
            if (auto found = file(extended); found.has_value())
                return found;
        }

        return {};
    };

    if (auto found = with_extensions(candidate); found.has_value())
        return found;
    std::error_code ec;
    if (!fs::is_directory(candidate, ec))
        return Optional<fs::path> {};
    auto config = TRY(read_package(candidate));
    if (config.has_value()) {
        auto main = config->as_object().get_string("main"sv);
        if (main.has_value() && !main->is_empty()) {
            auto bytes = main->bytes_as_string_view();
            auto path = candidate
                / fs::path(std::u8string(
                    reinterpret_cast<char8_t const*>(bytes.characters_without_null_termination()),
                    bytes.length()));
            if (auto found = with_extensions(path); found.has_value())
                return found;
            if (auto found = with_extensions(path / "index"); found.has_value())
                return found;
        }
    }

    return with_extensions(candidate / "index");
}

JS::ThrowCompletionOr<ModuleLoader::RequireResolution> ModuleLoader::resolve_require(
    std::string const& request, fs::path const& parent, std::vector<std::string> const* conditions,
    std::vector<fs::path> const* lookup_paths)
{
    if (view(request).starts_with("data:"sv, CaseSensitivity::CaseInsensitive))
        return error("ERR_MITE_UNSUPPORTED_REQUIRE_ESM",
            "Synchronous require of data ES modules is not implemented yet");
    if (request.empty())
        return error("ERR_INVALID_ARG_VALUE", "Module ID must not be empty", true);
    if (request.find('\0') != std::string::npos)
        return error("MODULE_NOT_FOUND", "Module ID contains a null byte");
    auto path
        = fs::path(std::u8string(reinterpret_cast<char8_t const*>(request.data()), request.size()));
    bool relative = request == "." || request == ".." || request.starts_with("./")
        || request.starts_with("../") || request.starts_with("..\\");
#ifdef _WIN32
    relative = relative || request.starts_with(".\\");
#endif
    if (!relative && !path.is_absolute()) {
        auto url = TRY(resolve_package(request, parent, true, 0, conditions, lookup_paths));
        if (url.scheme() == "mite-host"sv) {
            auto name = string(url.serialize()).substr(10);
            return RequireResolution { {}, {}, name, name };
        }

        if (url.scheme() == "node"sv) {
            auto name = string(url.serialize()).substr(5);
            return RequireResolution { {}, name, request == name ? name : "node:" + name, {} };
        }

        if (url.scheme() != "file"sv)
            return error("ERR_UNSUPPORTED_ESM_URL_SCHEME", "Unsupported module URL scheme");
        auto encoded = url.serialize_path();
        if (encoded.contains("%2f"sv, CaseSensitivity::CaseInsensitive)
            || encoded.contains("%5c"sv, CaseSensitivity::CaseInsensitive))
            return error("ERR_INVALID_MODULE_SPECIFIER",
                "Encoded separators are not allowed in package targets", true);
        if (url.file_path().contains('\0'))
            return error("ERR_INVALID_ARG_VALUE", "Module paths must not contain null bytes", true);
        auto resolved = url_path(url);
        std::error_code ec;
        if (!fs::is_regular_file(resolved, ec))
            return error("MODULE_NOT_FOUND", "Cannot find module '" + request + "'");
        auto canonical = real_path(resolved, ec);
        if (ec)
            return error("MODULE_NOT_FOUND", "Cannot resolve module '" + request + "'");
        return RequireResolution { canonical, {}, path_string(canonical), {} };
    }

    Optional<fs::path> found;
    if (!path.is_absolute() && lookup_paths) {
        for (auto const& directory : *lookup_paths) {
            found = TRY(legacy_path(directory / path));
            if (found.has_value())
                break;
        }
    } else {
        found = TRY(legacy_path(path.is_absolute() ? path : parent.parent_path() / path));
    }

    if (!found.has_value())
        return error("MODULE_NOT_FOUND", "Cannot find module '" + request + "'");
    auto filename = found.release_value();
    return RequireResolution { filename, {}, path_string(filename), {} };
}

JS::ThrowCompletionOr<void> ModuleLoader::add_child(JS::Object& parent, JS::Object& child)
{
    auto children = TRY(parent.get("children"_utf16));
    if (!children.is_object() || !JS::Array::is_engine_class_of(children.as_object()))
        return {};
    auto& array = children.as_object();
    auto length = TRY(array.get(m_vm.names.length));
    for (u32 index = 0; index < length.as_double(); ++index) {
        auto existing = TRY(array.get(index));
        if (existing.is_object() && &existing.as_object() == &child)
            return {};
    }

    TRY(array.create_data_property_or_throw(static_cast<u32>(length.as_double()), &child));
    return {};
}

JS::ThrowCompletionOr<void> ModuleLoader::remove_child(JS::Object& parent, JS::Object& child)
{
    auto children = TRY(parent.get("children"_utf16));
    if (!children.is_object() || !JS::Array::is_engine_class_of(children.as_object()))
        return {};
    auto& array = children.as_object();
    auto length = TRY(array.get(m_vm.names.length));
    u32 output = 0;
    for (u32 index = 0; index < length.as_double(); ++index) {
        auto value = TRY(array.get(index));
        if (value.is_object() && &value.as_object() == &child)
            continue;
        TRY(array.set(output++, value, JS::Object::ShouldThrowExceptions::Yes));
    }

    TRY(array.set(m_vm.names.length, JS::Value(output), JS::Object::ShouldThrowExceptions::Yes));
    return {};
}

JS::Completion ModuleLoader::require_error(JS::Completion completion, JS::Object& module)
{
    GC::RootVector<JS::Value> retained;
    retained.append(completion.value());
    auto exception = retained[0];
    if (!exception.is_object())
        return completion;
    auto code = exception.as_object().get_without_side_effects("code"_utf16);
    if (!code.is_string() || code.as_string().utf16_string_view() != "MODULE_NOT_FOUND"_utf16)
        return completion;
    GC::RootVector<JS::Value> stack;
    std::unordered_set<JS::Object*> visited;
    auto* current = &module;
    while (current && visited.insert(current).second) {
        auto filename = current->get_without_side_effects("filename"_utf16);
        if (filename.is_string())
            stack.append(filename);
        auto parent = current->get_without_side_effects("parent"_utf16);
        current = parent.is_object() ? &parent.as_object() : nullptr;
    }

    exception.as_object().define_direct_property(
        "requireStack"_utf16, JS::Array::create_from(m_realm, stack), JS::default_attributes);
    return completion;
}

GC::Ref<JS::NativeFunction> ModuleLoader::make_require(fs::path const&, GC::Ref<JS::Object> module)
{
    auto require = JS::NativeFunction::create(m_realm,
        GC::create_function(m_realm.vm().heap(), GC::captures(native_reference(*this), module),
            [](auto& captured_self, auto& module, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto* self = &captured_self.get();

                if (!vm.argument(0).is_string())
                    return self->error("ERR_INVALID_ARG_TYPE", "Module ID must be a string", true);
                // The caller's Module instance is the fixed parent; author patches
                // to its require method and the shared Module._load run before any
                // native resolution or cache lookup.
                auto callback = TRY(module->get("require"_utf16));
                auto result = JS::call(vm, callback, module.ptr(), vm.argument(0));
                if (result.is_error())
                    return self->require_error(result.release_error(), *module);
                return result.release_value();
            }),
        1, "require"_utf16);
    require->define_direct_property("cache"_utf16, m_commonjs_cache.ptr(), JS::default_attributes);
    require->define_direct_property("main"_utf16,
        m_main_module ? JS::Value(m_main_module.ptr()) : JS::js_undefined(),
        JS::default_attributes);
    GC::Root resolve { JS::NativeFunction::create(m_realm,
        GC::create_function(m_realm.vm().heap(), GC::captures(native_reference(*this), module),
            [](auto& captured_self, auto& module, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto* self = &captured_self.get();

                if (!vm.argument(0).is_string())
                    return self->error("ERR_INVALID_ARG_TYPE", "Module ID must be a string", true);
                GC::Root constructor { TRY(self->builtin("module")) };
                auto callback = TRY(constructor->get("_resolveFilename"_utf16));
                auto result = JS::call(vm, callback, constructor.ptr(), vm.argument(0),
                    module.ptr(), JS::Value(false), vm.argument(1));
                if (result.is_error())
                    return self->require_error(result.release_error(), *module);
                return result.release_value();
            }),
        2, "resolve"_utf16) };
    resolve->define_native_function(m_realm, "paths"_utf16,
        GC::create_function(m_realm.vm().heap(), GC::captures(native_reference(*this), module),
            [](auto& captured_self, auto& module, JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
                auto& self = captured_self.get();
                if (!vm.argument(0).is_string())
                    return self.error("ERR_INVALID_ARG_TYPE", "Module ID must be a string", true);

                // Reuse the loader's live lookup method with the same parent as
                // require and resolve. Inspecting paths does not resolve a filename.
                GC::Root constructor { TRY(self.builtin("module")) };
                auto callback = TRY(constructor->get("_resolveLookupPaths"_utf16));
                return JS::call(vm, callback, constructor.ptr(), vm.argument(0), module.ptr());
            }),
        1, JS::default_attributes);
    require->define_direct_property("resolve"_utf16, resolve.ptr(), JS::default_attributes);
    return require;
}

JS::ThrowCompletionOr<JS::Value> ModuleLoader::require_es_module(
    fs::path const& filename, GC::Ptr<JS::Object> parent)
{
    auto path = path_string(filename);
    if (!m_require_module)
        return error("ERR_REQUIRE_ESM", "Cannot require ES module " + path);
    if (!m_running_require_esm.insert(path).second)
        return error(
            "ERR_REQUIRE_CYCLE_MODULE", "Cannot require an ES module during its evaluation");
    ScopeGuard finish = [&] { m_running_require_esm.erase(path); };

    // Use the canonical ESM record. Static dependency loading enters the same
    // synchronous host hooks as import; no timer or promise jobs are drained.
    // An extensionless require has already selected ESM from the source,
    // independently of the package type used for ordinary imports.
    GC::Root module { TRY(
        load(path_to_url(filename), filename.extension().empty(), JS::js_undefined(), {}, true)) };
    auto resolved = [&](JS::PromiseCapability& capability) -> JS::ThrowCompletionOr<void> {
        GC::Root promise { static_cast<JS::Promise&>(*capability.promise()) };
        promise->set_is_handled();
        if (promise->state() == JS::Promise::State::Rejected)
            return JS::throw_completion(promise->result());
        if (promise->state() != JS::Promise::State::Fulfilled)
            return error("ERR_REQUIRE_ASYNC_MODULE", "Cannot require a pending ES module");

        return {};
    };

    TRY(resolved(module->load_requested_modules(nullptr)));
    switch (inspect_module_graph(*module)) {
    case ModuleGraphState::Asynchronous:
        return error(
            "ERR_REQUIRE_ASYNC_MODULE", "Cannot require an ES module graph with top-level await");
    case ModuleGraphState::Evaluating:
        return error(
            "ERR_REQUIRE_CYCLE_MODULE", "Cannot require an ES module during its evaluation");
    case ModuleGraphState::Incomplete:
        return error("ERR_REQUIRE_ASYNC_MODULE", "Cannot require an incomplete ES module graph");
    case ModuleGraphState::Synchronous:
        break;
    }

    TRY(module->link(m_vm));
    auto evaluation = TRY(module->evaluate(m_vm));
    TRY(resolved(*evaluation));

    GC::Root exports { module_namespace(m_vm, *module) };
    GC::RootVector<JS::Value> result;
    if (TRY(exports->has_own_property("module.exports"_utf16))) {
        result.append(TRY(exports->get("module.exports"_utf16)));
    } else {
        if (TRY(exports->has_own_property("default"_utf16))
            && !TRY(exports->has_own_property("__esModule"_utf16))) {
            // Use a genuine namespace with live re-exports and the Node interop
            // marker. Ordinary import still returns the unmodified namespace.
            auto source = u"export * from 'mite:internal/require-namespace';"
                          u"export { default } from 'mite:internal/require-namespace';"
                          u"export const __esModule = true;"sv;
            GC::Root metadata { m_vm.heap().allocate<ModuleSource>(
                string(path_to_url(filename).serialize()), module.ptr()) };
            auto parsed
                = JS::SourceTextModule::parse(source, m_realm, view(path), {}, metadata.ptr());
            VERIFY(!parsed.is_error());
            GC::Root facade { parsed.release_value() };
            TRY(resolved(facade->load_requested_modules(nullptr)));
            TRY(facade->link(m_vm));
            auto facade_evaluation = TRY(facade->evaluate(m_vm));
            TRY(resolved(*facade_evaluation));
            exports = module_namespace(m_vm, *facade).ptr();
        }

        result.append(exports.ptr());
    }

    GC::Root record { TRY(make_commonjs_module(filename, parent, false)) };
    record->define_direct_property("exports"_utf16, result[0], JS::default_attributes);
    record->define_direct_property("loaded"_utf16, JS::Value(true), JS::default_attributes);
    auto key = Utf16String::from_utf8_with_replacement_character(view(path));
    if (parent)
        TRY(add_child(*parent, *record));

    m_commonjs_cache->define_direct_property(key, record.ptr(), JS::default_attributes);
    return result[0];
}

JS::ThrowCompletionOr<JS::Value> ModuleLoader::load_commonjs(fs::path const& filename,
    GC::Ptr<JS::Object> parent, bool main, Utf16String const* imported_json)
{
    TRY(sync_commonjs_cache());
    auto filename_text = path_string(filename);
    auto key = Utf16String::from_utf8_with_replacement_character(view(filename_text));
    auto cached = TRY(m_commonjs_cache->get(key));
    if (cached.is_object()) {
        GC::Root cached_module { cached.as_object() };
        if (parent)
            TRY(add_child(*parent, *cached_module));
        return cached_module->get("exports"_utf16);
    }

    if (filename.extension() == ".node")
        return error("ERR_MITE_UNSUPPORTED_NATIVE_ADDON", "Native Node addons are not supported");
    bool json = filename.extension() == ".json";
    GC::Root<JS::Script> compiled;
    Optional<Utf16String> transformed;
    if (json && !imported_json) {
        auto file_url = string(path_to_url(filename).serialize());
        if (m_loads_in_progress.contains(file_url))
            return error("ERR_MITE_LOAD_HOOK_REENTRY", "Recursive module load hook: " + file_url);
        if (m_load_hook_dispatcher)
            transformed = TRY(run_load_hooks(
                file_url, "json"sv, JS::js_undefined(), {}, { .from_require = true }));
    }

    if (!json && m_prepared_commonjs_sources) {
        auto prepared = m_prepared_commonjs_sources->find(filename_text);
        if (prepared != m_prepared_commonjs_sources->end())
            transformed = prepared->second;
    }

    if (!json && !transformed.has_value()) {
        auto type = TRY(explicit_es_module(filename, !main));
        if (type.value_or(false))
            return require_es_module(filename, parent);
        auto file_url = string(path_to_url(filename).serialize());
        if (m_loads_in_progress.contains(file_url))
            return error("ERR_MITE_LOAD_HOOK_REENTRY", "Recursive module load hook: " + file_url);
        auto run_hook = m_load_hook_dispatcher.ptr() != nullptr;
        std::optional<std::string> source;
        if (!type.has_value()) {
            source = read_module_source(filename);
            if (!source.has_value())
                return error("MODULE_NOT_FOUND", "Cannot read module " + filename_text);
            GC::Root metadata { m_vm.heap().allocate<ModuleSource>(file_url) };
            auto parsed = JS::Script::parse(
                commonjs_source(*source), m_realm, view(filename_text), {}, metadata.ptr(), 0);
            if (parsed.is_error()) {
                if (m_require_module && parses_as_module(*source, m_realm, view(filename_text)))
                    return require_es_module(filename, parent);
                if (!run_hook)
                    return m_vm.throw_completion<JS::SyntaxError>(
                        parsed.error().first().to_utf16_string());
            } else if (!run_hook) {
                compiled = parsed.release_value().ptr();
            }
        }

        if (run_hook)
            transformed = TRY(run_load_hooks(file_url, "commonjs"sv, JS::js_undefined(), source,
                { .format_hint = type.has_value() ? LoadHookOptions::Hint::Resolved
                                                  : LoadHookOptions::Hint::Unspecified,
                    .from_require = true }));
    }

    GC::Root module { TRY(make_commonjs_module(filename, parent, main)) };
    GC::Root exports { TRY(module->get("exports"_utf16)).as_object() };
    if (main)
        m_main_module = module.ptr();
    auto require = make_require(filename, *module);
    m_commonjs_cache->define_direct_property(key, module.ptr(), JS::default_attributes);
    // Publish before executing: cycles must observe the initial exports object.
    auto execute = [&]() -> JS::ThrowCompletionOr<JS::Value> {
        if (parent)
            TRY(add_child(*parent, *module));
        if (json) {
            Utf16String text;
            if (imported_json) {
                text = *imported_json;
            } else if (transformed.has_value()) {
                text = transformed.release_value();
            } else {
                auto source = read_module_source(filename);
                if (!source.has_value())
                    return error("MODULE_NOT_FOUND", "Cannot read module " + filename_text);
                text = Utf16String::from_utf8_with_replacement_character(view(*source));
            }

            auto value = TRY(JS::JSONObject::parse_json(m_vm, json_module_text(std::move(text))));
            module->define_direct_property("exports"_utf16, value, JS::default_attributes);
        } else {
            if (!compiled) {
                Utf16String wrapped;
                if (transformed.has_value()) {
                    wrapped = commonjs_source(transformed->utf16_view());
                } else {
                    auto source = read_module_source(filename);
                    if (!source.has_value())
                        return error("MODULE_NOT_FOUND", "Cannot read module " + filename_text);
                    wrapped = commonjs_source(*source);
                }

                GC::Root metadata { m_vm.heap().allocate<ModuleSource>(
                    string(path_to_url(filename).serialize())) };
                auto parsed = JS::Script::parse(
                    wrapped, m_realm, view(filename_text), {}, metadata.ptr(), 0);
                if (parsed.is_error())
                    return m_vm.throw_completion<JS::SyntaxError>(
                        parsed.error().first().to_utf16_string());
                compiled = parsed.release_value().ptr();
            }

            auto function = TRY(m_vm.run(*compiled));
            GC::RootVector<JS::Value> arguments;
            arguments.append(exports);
            arguments.append(require);
            arguments.append(module.ptr());
            arguments.append(js_string(m_vm, path_string(filename)));
            arguments.append(js_string(m_vm, path_string(filename.parent_path())));
            TRY(JS::call(m_vm, function, exports,
                ReadonlySpan<JS::Value> { arguments.data(), arguments.size() }));
        }

        module->define_direct_property("loaded"_utf16, JS::Value(true), JS::default_attributes);
        return module->get("exports"_utf16);
    };

    auto identity = path_string(filename);
    auto inserted = m_running_commonjs.insert(identity).second;
    ScopeGuard finish = [&] {
        if (inserted)
            m_running_commonjs.erase(identity);
    };

    auto result = execute();
    if (result.is_error()) {
        // Cleanup can invoke user accessors on parent.children/cache proxies.
        // Retain the original exception and preserve it if cleanup also throws.
        GC::RootVector<JS::Value> retained;
        retained.append(result.error().value());
        if (parent) {
            auto cleanup = remove_child(*parent, *module);
            (void)cleanup;
        }

        auto cleanup = m_commonjs_cache->internal_delete(key);
        (void)cleanup;
    }

    if (!result.is_error() && !json) {
        // ESM retains the exports produced by real evaluation. Later user changes
        // to require.cache[file].exports affect require, not this original value.
        GC::RootVector<JS::Value> original;
        original.append(result.value());
        m_commonjs_esm_exports->define_direct_property(key, original[0], JS::default_attributes);
    }

    return result;
}

JS::ThrowCompletionOr<JS::Value> ModuleLoader::run_commonjs_entry()
{
    std::error_code ec;
    auto filename = real_path(m_entry_path, ec);
    if (ec)
        return error("MODULE_NOT_FOUND", "Cannot resolve entry module");
    return load_commonjs(filename, nullptr, true);
}

}
