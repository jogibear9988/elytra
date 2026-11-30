/** Keep ephemeral buckets inside the same protected tree as ordinary origin-private storage. */
#include "SessionFileStorage.h"
#include "native/file-access/Grants.h"
#include <QDir>
#include <QFileInfo>
#include <errno.h>

namespace Firefly {

ErrorOr<QByteArray> SessionFileStorage::profile_for(
    WebView::BrowsingSession& session, QByteArray const& canonical_profile)
{
    if (session.is_private() == WebView::IsPrivate::No)
        return canonical_profile;

    if (auto existing = m_profiles.find(session.id()); existing != m_profiles.end())
        return existing->second.canonical_path;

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

    m_profiles.emplace(
        session.id(), TemporaryProfile { session.make_weak_ptr(), move(directory), path });
    return path;
}

Optional<QByteArray> SessionFileStorage::existing_profile(WebView::StorageJar const& jar) const
{
    for (auto const& [id, profile] : m_profiles) {
        auto session = profile.session.strong_ref();
        if (session && session->storage_jar.ptr() == &jar)
            return profile.canonical_path;
    }

    return {};
}

void SessionFileStorage::sweep()
{
    std::erase_if(m_profiles, [](auto const& entry) { return !entry.second.session.ptr(); });
}

void SessionFileStorage::clear()
{
    m_profiles.clear();
}

}
