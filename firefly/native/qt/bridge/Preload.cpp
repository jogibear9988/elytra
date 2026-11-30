/** Validate preload bytes/paths and configure the owned native preload session. */
#include "../../window/TitleBar.h"
#include "../ChromeWindow.h"
#include "Impl.h"
#include "Value.h"
#include "modules/ModulePaths.h"
#include <AK/JsonObject.h>
#include <LibJS/Runtime/Error.h>
#include <LibJS/Runtime/VM.h>
#include <LibWebView/WebContentClient.h>
#include <LibWebView/WebContentPage.h>
#include <UI/Qt/WebContentView.h>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace Firefly {
using BridgeDetail::text;

JS::ThrowCompletionOr<Autoplay::Policy> Bridge::Impl::read_autoplay(JS::VM& vm, size_t index)
{
    auto value = vm.argument(index);
    if (value.is_undefined())
        return Autoplay::Policy::UpstreamDefault;
    if (!value.is_string())
        return preload_error(vm, "ERR_INVALID_ARG_TYPE", "Autoplay policy must be a string"sv);
    auto name = value.as_string().utf16_string_view();
    if (name == "no-user-gesture-required"_utf16)
        return Autoplay::Policy::NoUserGestureRequired;
    if (name == "user-gesture-required"_utf16)
        return Autoplay::Policy::UserGestureRequired;
    return preload_error(vm, "ERR_FIREFLY_UNSUPPORTED_API", "Unsupported autoplay policy"sv);
}

JS::Completion Bridge::Impl::preload_error(JS::VM& vm, char const* code, StringView message)
{
    auto error
        = JS::Error::create(realm, Utf16String::from_utf8_with_replacement_character(message));
    error->define_direct_property(
        "code"_utf16, text(vm, StringView(code, strlen(code))), JS::default_attributes);
    return JS::throw_completion(error);
}

JS::ThrowCompletionOr<Optional<Bridge::Impl::Preload>> Bridge::Impl::read_preload(
    JS::VM& vm, size_t preload_argument, size_t arguments_argument)
{
    auto arguments = TRY(read_process_arguments(vm, arguments_argument));
    auto value = vm.argument(preload_argument);
    if (value.is_undefined()) {
        if (!arguments.is_empty())
            return preload_error(vm, "ERR_FIREFLY_UNSUPPORTED_API",
                "additionalArguments requires a configured preload"sv);
        return Optional<Preload> {};
    }

    if (!value.is_string())
        return preload_error(vm, "ERR_INVALID_ARG_TYPE", "preload must be a string"sv);
    auto encoded = value.as_string().utf16_string_view().to_byte_string();
    if (encoded.is_error())
        return preload_error(
            vm, "ERR_INVALID_ARG_VALUE", "Preload filename must encode as UTF-8"sv);
    auto bytes = encoded.release_value();
    if (bytes.contains('\0') || bytes.length() > 4096)
        return preload_error(vm, "ERR_INVALID_ARG_VALUE", "Invalid preload filename"sv);
    auto path = Mite::ModulePaths::path_from_utf8(std::string(bytes.characters(), bytes.length()));
    if (!path.is_absolute())
        return preload_error(vm, "ERR_INVALID_ARG_VALUE", "preload must be absolute"sv);
    if (path.extension() == ".mjs")
        return preload_error(
            vm, "ERR_FIREFLY_UNSUPPORTED_API", "ES module preloads are not implemented"sv);
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error))
        return preload_error(
            vm, "ERR_FIREFLY_PRELOAD_READ_FAILED", "Preload is not a readable regular file"sv);
    std::ifstream input(path, std::ios::binary);
    std::string contents(65537, '\0');
    input.read(contents.data(), contents.size());
    auto count = static_cast<size_t>(input.gcount());
    if (input.bad() || (!input.eof() && input.fail()))
        return preload_error(vm, "ERR_FIREFLY_PRELOAD_READ_FAILED", "Cannot read preload"sv);
    if (count > 65536)
        return preload_error(vm, "ERR_FIREFLY_PRELOAD_TOO_LARGE", "Preload exceeds 64 KiB"sv);
    contents.resize(count);
    auto source = String::from_utf8(StringView(contents.data(), contents.size()));
    if (source.is_error())
        return preload_error(
            vm, "ERR_FIREFLY_PRELOAD_READ_FAILED", "Preload must be valid UTF-8"sv);
    auto process = TRY(read_process_config(vm, move(arguments)));
    size_t process_total = process.bytes;
    size_t total = count, configured = 1;
    for (auto const& [id, state] : windows)
        if (state.preload.has_value()) {
            total += state.preload->source.bytes().size();
            process_total += state.preload->process.bytes;
            ++configured;
        }

    if (total > 1024 * 1024 || process_total > 1024 * 1024 || configured > 16)
        return preload_error(
            vm, "ERR_FIREFLY_PRELOAD_TOO_LARGE", "Preload window/source budget exceeded"sv);
    auto filename = Mite::ModulePaths::path_string(path);
    auto dirname = Mite::ModulePaths::path_string(path.parent_path());
    return Optional<Preload> { Preload { source.release_value(),
        MUST(String::from_utf8(StringView(filename.data(), filename.size()))),
        MUST(String::from_utf8(StringView(dirname.data(), dirname.size()))), move(process) } };
}

void Bridge::Impl::configure_preloads(WebView::WebContentPage& page)
{
    if (stopping)
        return;
    configure_permission_page(page);
    if (web_request && &page.client().session() == &WebView::Application::default_session()) {
        if (auto result = web_request->bind(page); result.is_error())
            warnln("ERR_FIREFLY_WEB_REQUEST_CHANNEL: {}", result.error());
    }

    Web::WebDriver::BiDiSessionState state;
    state.is_active = true;
    for (auto const& [id, window] : windows) {
        (void)id;
        if (window.closing || !window.native_view())
            continue;
        // Enumerate default contexts too: a missing record in an owned helper
        // must fail closed rather than inherit a file/origin-global SDK bypass.
        if (window.native_view()->has_traversable()) {
            auto native_id = window.native_view()->traversable().id();
            JsonObject autoplay;
            autoplay.set("generation"sv, 1);
            StringView name = "upstream-default"sv;
            if (window.autoplay_policy == Autoplay::Policy::NoUserGestureRequired)
                name = "no-user-gesture-required"sv;
            else if (window.autoplay_policy == Autoplay::Policy::UserGestureRequired)
                name = "user-gesture-required"sv;
            autoplay.set("policy"sv, name);
            state.preload_scripts.append({ "firefly.autoplay.v1"_string, String {}, move(autoplay),
                Vector<String> {
                    MUST(String::formatted("{}-{}", native_id.namespace_id, native_id.local_id)) },
                {}, {} });
        }

        if (window.title_bar_overlay && window.window) {
            auto controls = title_bar_control_bounds(*window.window);
            auto left = controls.isEmpty() ? 0 : controls.right() + 1;
            auto width = window.window->width() - left;
            bool visible = !controls.isEmpty() && width > 0 && !window.window->isMinimized();
            JsonObject overlay;
            overlay.set("x"sv, visible ? left : 0);
            overlay.set("width"sv, visible ? width : 0);
            overlay.set("height"sv, visible ? controls.bottom() + 1 : 0);
            state.preload_scripts.append({ "firefly.title-bar-overlay.v1"_string, String {},
                move(overlay), Vector<String> { window.native_view()->handle() }, {}, {} });
        }

        JsonObject canvas;
        canvas.set("generation"sv, window.background_generation);
        canvas.set("color"sv, window.background_rgb);
        state.preload_scripts.append({ "firefly.canvas.v1"_string, String {}, move(canvas),
            Vector<String> { window.native_view()->handle() }, {}, {} });
    }

    for (auto const& [id, window] : windows) {
        if (window.closing || !window.native_view() || !window.preload.has_value())
            continue;
        auto const& preload = *window.preload;
        JsonObject metadata;
        metadata.set("filename"sv, preload.filename);
        metadata.set("dirname"sv, preload.dirname);
        metadata.set("process"sv, PreloadProcess::encode(preload.process));
        if (electron_compat)
            metadata.set("electronCompat"sv, true);
        state.preload_scripts.append({ "firefly.preload.v1"_string, preload.source, move(metadata),
            Vector<String> { window.native_view()->handle() }, {}, {} });
    }

    page.client().async_set_webdriver_bidi_session_state(move(state));
}
}
