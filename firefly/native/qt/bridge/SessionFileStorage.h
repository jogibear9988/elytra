/** Temporary filesystem profiles owned by the lifetime of a private browsing session. */
#pragma once

#include <AK/Error.h>
#include <AK/Optional.h>
#include <AK/WeakPtr.h>
#include <LibWebView/BrowsingSession.h>
#include <QByteArray>
#include <QCache>
#include <QList>
#include <QString>
#include <QTemporaryDir>
#include <memory>
#include <unordered_map>

namespace Firefly {

class SessionFileStorage {
public:
    // The canonical application profile is selected by the browser, never the renderer.
    ErrorOr<QByteArray> profile_for(WebView::BrowsingSession&, QByteArray const& canonical_profile);

    Optional<QByteArray> existing_profile(WebView::StorageJar const&) const;

    QString picker_directory(
        WebView::BrowsingSession const&, QString const& origin, QString const& id);

    void remember_picker_directory(
        WebView::BrowsingSession&, QString const& origin, QString const& id, QString directory);

    void sweep();

    void clear();

private:
    struct PickerDirectory {
        QString id;
        QString path;
    };

    struct SessionState {
        WeakPtr<WebView::BrowsingSession> session;
        std::unique_ptr<QTemporaryDir> directory;
        QByteArray canonical_path;
        QCache<QString, QList<PickerDirectory>> picker_directories { 128 };
    };

    SessionState& state_for(WebView::BrowsingSession&);

    std::unordered_map<u64, SessionState> m_sessions;
};

}
