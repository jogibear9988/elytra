/** Browser-owned provenance for reads requested by a local renderer document. */
#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/Function.h>
#include <AK/Optional.h>
#include <LibIPC/File.h>

namespace WebView {
class CanonicalDocument;
class CanonicalEnvironmentSettingsObject;
class CanonicalNavigable;
class CanonicalTraversable;
class NavigationLoader;
class WebContentClient;
class WebContentPage;
class WebWorkerClient;
}

namespace Web::HTML {
struct NavigationSourceSnapshot;
struct NavigationPopulationResult;
struct PreparedNavigationDescriptor;
}

namespace Firefly::LocalFiles {

// Thread-safe. The returned path describes the opened descriptor.
ErrorOr<ByteString> descriptor_path(int fd);

// The browser calls these on the event loop. Navigation can set its document
// before the asynchronous disk read completes.
// Only the native UI can mark an open as an intercepted file navigation.
void begin_browser_navigation(
    WebView::CanonicalTraversable&, Web::HTML::PreparedNavigationDescriptor);

void bind_intercepted_navigation(
    WebView::NavigationLoader const&, WebView::CanonicalNavigable const&);

Optional<bool> intercepted_body_is_valid(
    WebView::NavigationLoader const&, Web::HTML::NavigationPopulationResult const&);

void set_instance_directory(ByteString const&);

void bind_document(WebView::NavigationLoader const&, WebView::CanonicalDocument const&);

void record_read(WebView::NavigationLoader const&, ByteString canonical_path);

// Capture the canonical source's root on the browser thread. The opener handed
// to the file worker contains only immutable path scope.
void constrain_navigation(WebView::NavigationLoader const&, WebView::WebContentClient const&,
    Web::HTML::NavigationSourceSnapshot const&);

Function<ErrorOr<IPC::File>(ByteString const&)> navigation_opener(WebView::NavigationLoader const&);

ErrorOr<IPC::File> open_for_page(WebView::WebContentPage const&, ByteString const& path);

void bind_worker(
    WebView::WebWorkerClient const&, WebView::CanonicalEnvironmentSettingsObject const&);

bool can_share_worker(
    WebView::WebWorkerClient const&, WebView::CanonicalEnvironmentSettingsObject const&);

ErrorOr<IPC::File> open_for_worker(WebView::WebWorkerClient const&, ByteString const& path);

}
