/** Keep renderer scheduling separate from native window permission presence. */
#pragma once
#include <LibWebCommon/HTML/VisibilityState.h>
#include <LibWebView/Export.h>

namespace WebView {
class ViewImplementation;
}

namespace Firefly::ViewScheduling {
struct VisibilityUpdate {
    Web::HTML::VisibilityState effective;
    bool physical_changed;
};

VisibilityUpdate update_visibility(
    WebView::ViewImplementation const&, Web::HTML::VisibilityState physical);

Web::HTML::VisibilityState physical_visibility(
    WebView::ViewImplementation const&, Web::HTML::VisibilityState effective);

WEBVIEW_API void set_keep_active(WebView::ViewImplementation&, bool);

void forget(WebView::ViewImplementation const&);
}
