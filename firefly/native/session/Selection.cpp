/** Select a partition on the browser thread before creating its native view. */
#include "Selection.h"
#include <AK/StdLibExtras.h>
#include <LibWebView/Application.h>

namespace Firefly::Partitions {
namespace {
    thread_local RefPtr<WebView::BrowsingSession>* selected_slot;
    thread_local RefPtr<WebView::BrowsingSession>* factory_slot;
}

Selection::Selection(RefPtr<WebView::BrowsingSession>& slot)
    : m_previous(exchange(selected_slot, &slot))
{
}

Selection::~Selection()
{
    selected_slot = m_previous;
}

NonnullRefPtr<WebView::BrowsingSession> session_for_view(WebView::IsPrivate is_private)
{
    if (is_private == WebView::IsPrivate::Yes && selected_slot) {
        auto* slot = exchange(selected_slot, nullptr);
        VERIFY(!factory_slot);
        factory_slot = slot;
    }

    return WebView::Application::session_for_new_view(is_private);
}

RefPtr<WebView::BrowsingSession>* take_factory_slot()
{
    return exchange(factory_slot, nullptr);
}

}
