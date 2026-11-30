/** Browser-owned provenance for reads requested by a local renderer document. */
#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <LibIPC/File.h>

namespace WebView {
class CanonicalDocument;
class CanonicalEnvironmentSettingsObject;
class NavigationLoader;
class WebContentPage;
class WebWorkerClient;
}

namespace Firefly::LocalFiles {

// Thread-safe. The returned path describes the opened descriptor.
ErrorOr<ByteString> descriptor_path(int fd);

// The browser calls these on the event loop. Navigation can set its document
// before the asynchronous disk read completes.
void set_instance_directory(ByteString const&);
void bind_document(WebView::NavigationLoader const&, WebView::CanonicalDocument const&);
void record_read(WebView::NavigationLoader const&, ByteString canonical_path);
ErrorOr<IPC::File> open_for_page(WebView::WebContentPage const&, ByteString const& path);

void bind_worker(
    WebView::WebWorkerClient const&, WebView::CanonicalEnvironmentSettingsObject const&);
bool can_share_worker(
    WebView::WebWorkerClient const&, WebView::CanonicalEnvironmentSettingsObject const&);
ErrorOr<IPC::File> open_for_worker(WebView::WebWorkerClient const&, ByteString const& path);

}
