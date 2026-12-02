/** Apply awake scheduling without converting a hidden window into permission presence. */
#include "View.h"
#include <AK/HashMap.h>
#include <AK/NeverDestroyed.h>
#include <AK/ThreadID.h>
#include <LibWebView/CanonicalTraversable.h>
#include <LibWebView/ViewImplementation.h>

namespace Firefly::ViewScheduling {
namespace {
    using Web::HTML::VisibilityState;

    struct Registry {
        AK::ThreadID owner { AK::ThreadID::current() };
        HashMap<WebView::ViewImplementation const*, VisibilityState> physical;
    };

    auto& overrides()
    {
        static NeverDestroyed<Registry> registry;
        VERIFY(registry->owner == AK::ThreadID::current());
        return registry->physical;
    }
}

VisibilityUpdate update_visibility(
    WebView::ViewImplementation const& view, VisibilityState physical)
{
    auto& states = overrides();
    auto it = states.find(&view);
    if (it == states.end())
        return { physical, false };
    bool changed = it->value != physical;
    it->value = physical;
    return { VisibilityState::Visible, changed };
}

VisibilityState physical_visibility(
    WebView::ViewImplementation const& view, VisibilityState effective)
{
    return overrides().get(&view).value_or(effective);
}

void set_keep_active(WebView::ViewImplementation& view, bool keep_active)
{
    auto& states = overrides();
    auto it = states.find(&view);
    if (keep_active) {
        if (it != states.end())
            return;
        auto physical = view.has_traversable() ? view.traversable().system_visibility_state()
                                               : VisibilityState::Hidden;
        states.set(&view, physical);
        if (view.has_traversable())
            view.set_system_visibility_state(physical);
    } else if (it != states.end()) {
        auto physical = it->value;
        states.remove(&view);
        if (view.has_traversable())
            view.set_system_visibility_state(physical);
    }
}

void forget(WebView::ViewImplementation const& view)
{
    overrides().remove(&view);
}
}
