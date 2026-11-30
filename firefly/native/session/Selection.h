/** Transfer a named session into exactly one embedded view constructor. */
#pragma once

#include <AK/RefPtr.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/Export.h>

namespace Firefly::Partitions {

class Selection {
public:
    WEBVIEW_API explicit Selection(RefPtr<WebView::BrowsingSession>&);

    WEBVIEW_API ~Selection();

    Selection(Selection const&) = delete;
    Selection& operator=(Selection const&) = delete;

private:
    RefPtr<WebView::BrowsingSession>* m_previous {};
};

NonnullRefPtr<WebView::BrowsingSession> session_for_view(WebView::IsPrivate);

// Consumed only while session_for_view calls the native application factory.
RefPtr<WebView::BrowsingSession>* take_factory_slot();

}
