/** Keep ephemeral buckets inside the same protected tree as ordinary origin-private storage. */
#include "SessionFileStorage.h"
#include "native/file-access/Grants.h"
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <errno.h>

namespace Firefly {

SessionFileStorage::SessionState& SessionFileStorage::state_for(WebView::BrowsingSession& session)
{
    auto& state = m_sessions.try_emplace(session.id()).first->second;
    state.session = session.make_weak_ptr();
    return state;
}

ErrorOr<QByteArray> SessionFileStorage::profile_for(
    WebView::BrowsingSession& session, QByteArray const& canonical_profile)
{
    if (session.is_private() == WebView::IsPrivate::No)
        return canonical_profile;

    auto& state = state_for(session);
    if (state.directory)
        return state.canonical_path;

    TRY(FileAccessGrants::ensure_private_area(
        StringView(canonical_profile.constData(), canonical_profile.size())));
    auto prefix = QDir(QString::fromUtf8(canonical_profile))
                      .filePath(QStringLiteral("ElytraOriginFiles/.session-XXXXXX"));
    auto directory = std::make_unique<QTemporaryDir>(prefix);
    if (!directory->isValid())
        return Error::from_errno(EIO);
    auto path = QFileInfo(directory->path()).canonicalFilePath().toUtf8();
    if (path.isEmpty())
        return Error::from_errno(EIO);

    state.directory = move(directory);
    state.canonical_path = path;
    return path;
}

Optional<QByteArray> SessionFileStorage::existing_profile(WebView::StorageJar const& jar) const
{
    for (auto const& [id, state] : m_sessions) {
        auto session = state.session.strong_ref();
        if (state.directory && session && session->storage_jar.ptr() == &jar)
            return state.canonical_path;
    }

    return {};
}

QString SessionFileStorage::picker_directory(
    WebView::BrowsingSession const& session, QString const& origin, QString const& id)
{
    auto state = m_sessions.find(session.id());
    if (state == m_sessions.end())
        return {};
    auto* directories = state->second.picker_directories.object(origin);
    if (!directories)
        return {};
    auto entry = std::ranges::find(*directories, id, &PickerDirectory::id);
    if (entry == directories->end())
        return {};

    auto path = entry->path;
    directories->move(entry - directories->begin(), 0);
    return path;
}

void SessionFileStorage::remember_picker_directory(
    WebView::BrowsingSession& session, QString const& origin, QString const& id, QString directory)
{
    auto& cache = state_for(session).picker_directories;
    auto* directories = cache.object(origin);
    if (!directories) {
        directories = new QList<PickerDirectory>;
        cache.insert(origin, directories);
    }

    auto entry = std::ranges::find(*directories, id, &PickerDirectory::id);
    if (entry != directories->end())
        directories->erase(entry);
    constexpr qsizetype max_ids = 16;
    if (directories->size() == max_ids)
        directories->removeLast();
    directories->prepend(PickerDirectory { id, move(directory) });
}

void SessionFileStorage::sweep()
{
    std::erase_if(m_sessions, [](auto const& entry) { return !entry.second.session.ptr(); });
}

void SessionFileStorage::clear()
{
    m_sessions.clear();
}

}
