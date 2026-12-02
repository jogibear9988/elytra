/**
 * Native renderer probe for process/load/script acceptance. This diagnostic executable does
 * not define application-facing Firefly APIs.
 */

#include "../tests/protocol/Arguments.h"
#include "HelperDirectory.h"
#include <AK/LexicalPath.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Process.h>
#include <LibCore/Promise.h>
#include <LibCore/Timer.h>
#include <LibGfx/SystemTheme.h>
#include <LibMain/Main.h>
#include <LibURL/Parser.h>
#include <LibWebCommon/WebView/Utilities.h>
#include <LibWebView/Application.h>
#include <LibWebView/CanonicalTraversable.h>
#include <LibWebView/HeadlessWebView.h>
#include <LibWebView/WebContentClient.h>
#include <cstdio>

namespace Firefly {

static ErrorOr<void> wait_for_renderer_condition(Core::EventLoop& loop, Function<bool()> predicate)
{
    bool timed_out = false;
    auto timer = Core::Timer::create_single_shot(
        AK::Duration::from_seconds(15), [&] { timed_out = true; });
    timer->start();
    loop.spin_until([&] { return timed_out || predicate(); });
    timer->stop();
    if (timed_out)
        return Error::from_string_literal("Timed out waiting for the renderer");
    return {};
}

static ErrorOr<String> await_page_info(WebView::ViewImplementation& view, Core::EventLoop& loop)
{
    auto info = view.request_internal_page_info(WebView::PageInfoType::Text);
    TRY(wait_for_renderer_condition(
        loop, [&] { return info->is_resolved() || info->is_rejected(); }));
    return info->await();
}

// Own the embedding callbacks, while reusing upstream's process launch, IPC,
// view and compositor. No Mite host capabilities are installed in WebContent.
class RendererApplication final : public WebView::Application {
    WEB_VIEW_APPLICATION(RendererApplication)
public:
    explicit RendererApplication(
        ByteString helper_directory = ByteString(FIREFLY_LADYBIRD_DIRECTORY))
        : WebView::Application(move(helper_directory))
    {
    }

    static ErrorOr<NonnullOwnPtr<RendererApplication>> create_checked(
        Main::Arguments const& arguments, Optional<ByteString> const& selected)
    {
        auto app = adopt_own(
            *new RendererApplication(selected.value_or(ByteString(FIREFLY_LADYBIRD_DIRECTORY))));
        if (selected.has_value())
            TRY(Diagnostics::verify_selected_paths(*selected));
        TRY(app->initialize(arguments));
        if (selected.has_value()) {
            outln("PROBE_HELPER_DIRECTORY={}", *selected);
            outln("PROBE_RESOURCE_ROOT={}", WebView::s_ladybird_resource_root);
        }

        return app;
    }

    ErrorOr<int> check_session_routing()
    {
        auto theme_path
            = LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv);
        auto theme = TRY(Gfx::load_system_theme(theme_path.string()));
        auto size = Web::DevicePixelSize { 320, 200 };
        auto first = WebView::HeadlessWebView::create(theme, size, WebView::IsPrivate::Yes);
        auto address = URL::Parser::basic_parse("data:text/html,<p>original-private-session</p>"sv);
        VERIFY(address.has_value());
        bool loaded = false;
        first->on_load_finish = [&](URL::URL const& url) {
            if (url == *address)
                loaded = true;
        };

        first->load_from_browser_ui(*address);
        TRY(wait_for_renderer_condition(*m_loop, [&] { return loaded; }));
        reset_private_browsing_session();
        auto second = WebView::HeadlessWebView::create(move(theme), size, WebView::IsPrivate::Yes);
        if (&first->session() == &second->session())
            return Error::from_string_literal("Private session reset reused the old session");
        (void)TRY(await_page_info(*second, *m_loop));

        loaded = false;
        auto previous_client = RefPtr { &first->page().client() };
        auto& traversable = first->traversable();
        TRY(Core::Process::terminate_process(
            previous_client->pid(), Core::Process::TerminationMode::Forceful));
        TRY(wait_for_renderer_condition(*m_loop, [&] {
            auto page = traversable.display_page();
            return page && page->is_open() && &page->client() != previous_client.ptr();
        }));
        if (&first->page().client().session() != &first->session())
            return Error::from_string_literal("The replacement renderer lost its browsing session");
        TRY(wait_for_renderer_condition(*m_loop, [&] { return loaded; }));
        auto text = TRY(await_page_info(*first, *m_loop));
        if (!text.contains("original-private-session"sv))
            return Error::from_string_literal("The replacement renderer did not restore the page");

        auto entry = traversable.session_history().current_entry().descriptor();
        auto wrong_kind = launch_child_frame_web_content_process(WebView::IsPrivate::No,
            traversable.remote_navigable_graph(), traversable.id(), entry,
            traversable.system_visibility_state());
        auto missing_owner = launch_child_frame_web_content_process(WebView::IsPrivate::Yes,
            traversable.remote_navigable_graph(), allocate_ui_process_cross_process_id(),
            move(entry), traversable.system_visibility_state());
        if (!wrong_kind.is_error() || !missing_owner.is_error())
            return Error::from_string_literal("Navigation admitted a mismatched or missing owner");

        auto popup_client = TRY(launch_web_content_process_without_page(first->session()));
        auto& popup_page = popup_client->open_initial_page_for_new_top_level_traversable();
        auto adopted = WebView::HeadlessWebView::create_child(
            *first, popup_page.traversable(), WebView::HeadlessWebView::IsOwnedByParent::Yes);
        if (&adopted->session() != &first->session())
            return Error::from_string_literal("Adopted page lost its original browsing session");
        (void)TRY(await_page_info(*adopted, *m_loop));

        outln("PASS replacement and adopted renderers preserve their browsing session after reset");
        return 0;
    }

    ErrorOr<int> run_probe(Optional<Utf16String> const& await_page_title)
    {
        auto const& options = browser_options();
        if (options.urls.size() != 1)
            return Error::from_string_literal("The renderer probe requires exactly one URL");
        auto mode = options.headless_mode.value();
        if (mode == WebView::HeadlessMode::Test)
            return Error::from_string_literal(
                "The renderer probe does not expose internal test mode");
        auto theme_path
            = LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv);
        auto theme = TRY(Gfx::load_system_theme(theme_path.string()));
        auto view = WebView::HeadlessWebView::create(
            move(theme), { options.window_width, options.window_height });
        auto& loop = *m_loop;
        auto deadline = Core::Timer::create_single_shot(AK::Duration::from_seconds(30), [&] {
            if (await_page_title.has_value())
                warnln("Firefly renderer probe timed out waiting for title: {}", *await_page_title);
            else
                warnln("Firefly renderer probe timed out");
            loop.quit(1);
        });
        RefPtr<Core::Timer> screenshot_timer;
        bool loaded = false;
        view->on_close = [&] { loop.quit(0); };
        view->on_web_content_crashed = [&](auto) {
            warnln("Firefly WebContent crashed");
            loop.quit(1);
        };

        bool captured = false;
        auto capture = [&] {
            if (captured || !loaded || mode == WebView::HeadlessMode::Manual)
                return;
            if (await_page_title.has_value() && view->title() != *await_page_title)
                return;

            captured = true;
            if (mode == WebView::HeadlessMode::Screenshot) {
                screenshot_timer = Core::Timer::create_single_shot(
                    AK::Duration::from_seconds(options.screenshot_delay), [&] {
                        view->take_screenshot(WebView::ViewImplementation::ScreenshotType::Full)
                            ->when_resolved([&](auto const& path) {
                                outln("Screenshot: {}", path);
                                loop.quit(0);
                            })
                            .when_rejected([&](auto const& error) {
                                warnln("Screenshot failed: {}", error);
                                loop.quit(1);
                            });
                    });
                screenshot_timer->start();
                return;
            }

            auto type = mode == WebView::HeadlessMode::LayoutTree
                ? WebView::PageInfoType::LayoutTree
                : WebView::PageInfoType::Text;
            view->request_internal_page_info(type)
                ->when_resolved([&](auto const& text) {
                    outln("{}", text);
                    loop.quit(0);
                })
                .when_rejected([&](auto const& error) {
                    warnln("Page information failed: {}", error);
                    loop.quit(1);
                });
        };

        view->on_load_finish = [&](auto const& url) {
            if (loaded || !options.urls.first().equals(url, URL::ExcludeFragment::Yes))
                return;
            loaded = true;
            outln("WebContent PID: {}", view->web_content_pid());
            fflush(stdout); // The parent may inspect this owned live helper in manual mode.
            capture();
        };

        view->on_title_change = [&](auto const&) { capture(); };

        view->load_from_browser_ui(options.urls.first());
        deadline->start();
        return loop.exec();
    }

private:
    void create_platform_options(WebView::BrowserOptions& browser, WebView::RequestServerOptions&,
        WebView::WebContentOptions&) override
    {
        if (!browser.headless_mode.has_value())
            browser.headless_mode = WebView::HeadlessMode::Text;
        browser.disable_sql_database = WebView::DisableSQLDatabase::Yes;
        browser.enable_content_blocker = WebView::EnableContentBlocker::No;
    }

    Core::EventLoop& create_platform_event_loop() override
    {
        m_loop = &Core::EventLoop::initialize_for_current_thread();
        return *m_loop;
    }

    bool should_coordinate_browser_process() const override
    {
        return false;
    }

    Core::EventLoop* m_loop { nullptr };
};

}

ErrorOr<int> ladybird_main(Main::Arguments arguments)
{
#ifndef FIREFLY_DIAGNOSTIC_ARGUMENTS_OWNED
    Firefly::Tests::ProtocolArguments native_arguments;
    TRY(native_arguments.initialize(arguments));
    arguments = native_arguments.arguments();
#endif
    bool check_session_routing
        = arguments.strings.size() > 1 && arguments.strings[1] == "--check-session-routing"sv;
    Vector<StringView> probe_arguments;
    if (check_session_routing) {
        probe_arguments.append(arguments.strings.first());
        for (auto argument : arguments.strings.slice(2))
            probe_arguments.append(argument);
        arguments.strings = probe_arguments.span();
    }

    Firefly::Diagnostics::HelperDirectoryOption helper;
    TRY(helper.parse(arguments));
    arguments.strings = helper.arguments.span();
    // A development probe must not attach to or alter a user's browser profile.
    Vector<StringView> isolated_arguments;
    isolated_arguments.append(arguments.strings.first());
    isolated_arguments.append("--temporary-profile"sv);
    Optional<Utf16String> await_page_title;
    constexpr auto title_option = "--await-page-title="sv;
    for (auto argument : arguments.strings.slice(1)) {
        if (argument.starts_with(title_option)) {
            auto title = argument.substring_view(title_option.length());
            if (title.is_empty() || await_page_title.has_value())
                return Error::from_string_literal("The renderer probe requires one nonempty title");
            await_page_title = Utf16String::from_utf8_with_replacement_character(title);
        } else {
            isolated_arguments.append(argument);
        }
    }

    if (check_session_routing && await_page_title.has_value())
        return Error::from_string_literal("Session routing does not wait for a page title");
    arguments.strings = isolated_arguments.span();
    auto application
        = TRY(Firefly::RendererApplication::create_checked(arguments, helper.selected));
    if (check_session_routing)
        return application->check_session_routing();
    return application->run_probe(await_page_title);
}
