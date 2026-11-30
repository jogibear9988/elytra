/** Own hook installation, callback dispatch and teardown before the VM is destroyed. */
#include "../ChromeWindow.h"
#include "../PreloadHooks.h"
#include "Impl.h"
#include "TransportHooks.h"
#include "Value.h"
#include "core/EventLoop.h"
#include <AK/JsonObject.h>
#include <LibCore/EventLoop.h>
#include <LibJS/Runtime/AbstractOperations.h>
#include <LibJS/Runtime/PrimitiveString.h>
#include <LibWebView/PermissionManager.h>
#include <QTimer>
#include <UI/Qt/WebContentView.h>

namespace Firefly {
using BridgeDetail::text;

Bridge::Impl::Impl(JS::VM& vm, JS::Realm& realm, Mite::EventLoop& jobs, Core::EventLoop& gui,
    std::optional<int>& exit_code, bool electron_compat,
    std::function<std::optional<bool>()> sandbox_launch_policy)
    : vm(vm)
    , realm(realm)
    , jobs(jobs)
    , gui(gui)
    , exit_code(exit_code)
    , electron_compat(electron_compat)
    , sandbox_launch_policy(std::move(sandbox_launch_policy))
{
    application_menu = std::make_unique<ApplicationMenu>(*context,
        [this](int generation, int command, bool checked, QWidget* focused, int modifiers) {
            if (stopping)
                return;
            int window_id = 0;
            for (auto const& [id, state] : windows)
                if (state.kind == State::Kind::WindowMain && !state.closing && focused
                    && (focused == state.window || state.window->isAncestorOf(focused))) {
                    window_id = id;
                    break;
                }

            JsonObject metadata;
            metadata.set("generation"sv, generation);
            metadata.set("command"sv, command);
            metadata.set("checked"sv, checked);
            metadata.set("modifiers"sv, modifiers & 15);
            metadata.set("triggeredByAccelerator"sv, (modifiers & 16) != 0);
            enqueue(window_id, "menu-click", metadata.serialized().to_byte_string());
        });
    dock_menu = std::make_unique<ApplicationMenu>(
        *context,
        [this](int generation, int command, bool checked, QWidget*, int modifiers) {
            if (stopping)
                return;
            JsonObject metadata;
            metadata.set("generation"sv, generation);
            metadata.set("command"sv, command);
            metadata.set("checked"sv, checked);
            metadata.set("modifiers"sv, modifiers & 15);
            metadata.set("triggeredByAccelerator"sv, (modifiers & 16) != 0);
            enqueue(0, "dock-menu-click", metadata.serialized().to_byte_string());
        },
        true);
    ipc_timer = Core::Timer::create_repeating(AK::Duration::from_seconds(1), [this] {
        expire_ipc_events();
        expire_permissions();
        for (auto const& partition : partitions) {
            if (partition)
                partition->permission_manager->run_expiry();
        }

        sweep_file_access();
        if (web_request)
            web_request->sweep();
    });
    ipc_timer->start();
    initialize_protocols();
    initialize_permissions();
    initialize_file_access();
    initialize_web_request();
    set_preload_configurator([this](auto&, auto& page) { configure_preloads(page); });
    set_native_ipc_handler([this](auto& page, auto navigable, auto params, NativeIpcKind kind) {
        receive_ipc(page, navigable, move(params), kind);
    });
}

Bridge::Impl::~Impl()
{
    stop();
}

JS::Completion Bridge::Impl::retired_binding(JS::VM& vm)
{
    GC::Root error { JS::Error::create(vm.realm(), "Application host is stopped"_utf16) };
    error->define_direct_property("code"_utf16,
        JS::PrimitiveString::create(vm, "ERR_FIREFLY_APP_EXITED"_utf16), JS::default_attributes);
    return JS::throw_completion(error);
}

void Bridge::Impl::stop()
{
    revoke_native_captures();
    if (stopping)
        return;
    stopping = true;
    if (web_request)
        web_request->stop();
    web_request = nullptr;
    stop_file_access();
    Permissions::install_hooks({});
    reset_permissions(0);
    permission_check = nullptr;
    frames.clear();
    set_preload_configurator({});
    set_native_ipc_handler({});
    ipc_timer->stop();
    sandbox.stop();
    tracing.reset();
    stop_protocols();
    if (desktop_capture)
        desktop_capture->stop();
    if (notifications)
        notifications->stop();
    if (dialogs)
        dialogs->stop();
    if (global_shortcuts)
        global_shortcuts->stop();
    if (power_monitor)
        power_monitor->stop();
    if (power_save_blocker)
        power_save_blocker->stop();
    if (shell_service)
        shell_service->stop();
    if (system_preferences)
        system_preferences->stop();
    if (network_state)
        network_state->stop();
    if (application_menu)
        application_menu->stop();
    if (dock_menu)
        dock_menu->stop();
    while (!windows.empty())
        close_contents(windows.begin()->first, true);
    context.reset(); // Cancel queued Qt callbacks before the Mite VM goes away.
    handler = nullptr;
    api = nullptr;
}

void Bridge::Impl::deliver(int id, ByteString const& type, ByteString const& data)
{
    if (stopping || !handler)
        return;
    if (type == "web-request"sv) {
        auto parsed = JsonValue::from_string(data);
        if (parsed.is_error() || !parsed.value().is_object())
            return;
        auto token = parsed.value().as_object().get_u32("token"sv);
        auto epoch = parsed.value().as_object().get_u32("epoch"sv);
        if (!token.has_value() || !epoch.has_value() || !web_request
            || !web_request->current(*token, *epoch))
            return;
    }

    if (type == "permission-request"sv && !permission_event_current(data))
        return;
    if (jobs.is_busy() || (dialogs && dialogs->is_synchronous())) {
        QTimer::singleShot(1, context.get(), [this, id, type, data] { deliver(id, type, data); });
        return;
    }

    Tracing::Recorder::Scope scope(
        tracing, type.starts_with("ipc-"sv) ? "firefly.ipc" : "firefly.main", type.characters());
    jobs.dispatch([&] {
        return JS::call(
            vm, *handler, JS::js_undefined(), JS::Value(id), text(vm, type), text(vm, data));
    });
    if (jobs.status())
        gui.quit(jobs.status());
}

void Bridge::Impl::enqueue(int id, ByteString type, ByteString data)
{
    if (stopping)
        return;
    QTimer::singleShot(0, context.get(),
        [this, id, type = move(type), data = move(data)] { deliver(id, type, data); });
}
}
