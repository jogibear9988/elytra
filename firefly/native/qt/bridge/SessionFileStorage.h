/** Temporary filesystem profiles owned by the lifetime of a private browsing session. */
#pragma once

#include <AK/Error.h>
#include <AK/Optional.h>
#include <AK/WeakPtr.h>
#include <LibWebView/BrowsingSession.h>
#include <QByteArray>
#include <QTemporaryDir>
#include <memory>
#include <unordered_map>

namespace Firefly {

class SessionFileStorage {
public:
    // The canonical application profile is selected by the browser, never the renderer.
    ErrorOr<QByteArray> profile_for(WebView::BrowsingSession&, QByteArray const& canonical_profile);

    Optional<QByteArray> existing_profile(WebView::StorageJar const&) const;

    void sweep();

    void clear();

private:
    struct TemporaryProfile {
        WeakPtr<WebView::BrowsingSession> session;
        std::unique_ptr<QTemporaryDir> directory;
        QByteArray canonical_path;
    };

    std::unordered_map<u64, TemporaryProfile> m_profiles;
};

}
