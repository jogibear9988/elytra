/** Bounded byte snapshots avoid passing descriptors whose later read could grow without limit. */
#include "Picker.h"
#include <AK/LexicalPath.h>
#include <AK/ScopeGuard.h>
#include <LibCore/File.h>
#include <QDir>
#include <QFileInfo>
#include <errno.h>
#include <sys/stat.h>

#ifdef AK_OS_WINDOWS
#include "../file-access/WindowsFiles.h"
#endif

namespace Firefly {
ErrorOr<Vector<Web::HTML::SelectedFile>> FilePicker::snapshot(
    QStringList const& paths, bool multiple)
{
    if (paths.size() > static_cast<qsizetype>(max_files) || (!multiple && paths.size() > 1))
        return Error::from_string_literal("File selection count exceeds policy");
    Vector<Web::HTML::SelectedFile> selected;
    if (paths.isEmpty())
        return selected;
    auto storage = TRY(ByteBuffer::create_uninitialized(max_file_bytes + 1));
    size_t total = 0;
    for (auto const& path : paths) {
        auto encoded = path.toUtf8();
        if (!QDir::isAbsolutePath(path) || path.contains(QChar::Null) || encoded.size() > 4096)
            return Error::from_string_literal("File selection path must be absolute and bounded");
        StringView native(encoded.constData(), encoded.size());
        // Nonblocking open avoids waiting for a FIFO writer. Check the opened handle
        // with fstat so path replacement cannot bypass regular-file validation.
#ifdef AK_OS_WINDOWS
        auto file = TRY(WindowsFileAccess::open_absolute(native, FileAccessGrants::Kind::File));
#else
        auto file = TRY(Core::File::open(
            native, Core::File::OpenMode::Read | Core::File::OpenMode::Nonblocking));
#endif
        auto metadata = TRY(file->stat());
        if (!S_ISREG(metadata.st_mode) || metadata.st_size < 0
            || static_cast<u64>(metadata.st_size) > max_file_bytes)
            return Error::from_string_literal("Only bounded regular files may be selected");
        size_t size = 0;
        while (size < storage.size()) {
            auto read = TRY(file->read_some(storage.bytes().slice(size)));
            if (read.is_empty())
                break;
            size += read.size();
        }

        if (size > max_file_bytes || size > max_total_bytes - total)
            return Error::from_string_literal("File selection byte budget exceeded");
        total += size;
        // All-or-nothing: a later failure destroys earlier snapshots. File names
        // follow HTML's basename-only rule; this is not getPathForFile provenance.
        selected.append({ Utf16String::from_utf8(LexicalPath::basename(native)),
            TRY(ByteBuffer::copy(storage.bytes().slice(0, size))) });
    }

    return selected;
}

Vector<Web::HTML::SelectedFile> FilePicker::capture_drop(
    FileAccessGrants::Document document, QStringList const& paths)
{
    for (auto const& grant : m_drop_grants)
        m_grants.release(m_drop_document, grant.token);
    m_drop_grants.clear();
    m_drop_document = document;

    Vector<Web::HTML::SelectedFile> files;
    if (paths.size() > static_cast<qsizetype>(max_files))
        return files;

    size_t available = max_total_bytes;
    for (auto const& path : paths) {
        auto encoded = path.toUtf8();
        auto directory = QFileInfo(path).isDir();
        auto granted = m_grants.admit(document, StringView(encoded.constData(), encoded.size()),
            directory ? FileAccessGrants::Kind::Directory : FileAccessGrants::Kind::File);
        if (granted.is_error())
            continue;

        auto const& handle = granted.value();
        ArmedScopeGuard release = [&] { m_grants.release(document, handle.token); };
        ByteBuffer contents;
        bool has_snapshot = false;
        if (!directory) {
            auto before = m_grants.file_version(document, handle.token);
            if (before.is_error())
                continue;
            auto limit = min(available, max_file_bytes);
            if (before.value().size <= limit) {
                auto copied = [&]() -> ErrorOr<ByteBuffer> {
                    ByteBuffer data;
                    while (data.size() <= limit) {
                        auto block = TRY(m_grants.read(document, handle.token, data.size(),
                            min(FileAccessGrants::max_read_size, limit - data.size() + 1)));
                        if (block.is_empty())
                            return data;
                        TRY(data.try_append(block.bytes()));
                    }

                    return Error::from_errno(E2BIG);
                }();
                auto after = m_grants.file_version(document, handle.token);
                if (copied.is_error() || after.is_error()
                    || before.value().fingerprint != after.value().fingerprint)
                    continue;
                contents = copied.release_value();
                available -= contents.size();
                has_snapshot = true;
            }
        }

        // A large regular file still has a read capability. Only its eager
        // legacy snapshot is omitted from the event payload.
        Web::HTML::SelectedFile file { Utf16String::from_utf8(handle.name), move(contents) };
        file.set_drop_ticket(handle.token, directory, has_snapshot);
        files.append(move(file));
        m_drop_grants.append(granted.release_value());
        release.disarm();
    }

    return files;
}

ErrorOr<FileAccessGrants::Handle> FilePicker::redeem_drop(FileAccessGrants::Document document,
    String const& ticket, StringView profile_data, Optional<StringView> origin_key)
{
    if (m_drop_document != document)
        return Error::from_errno(EACCES);
    auto original
        = m_drop_grants.find_if([&](auto const& handle) { return handle.token == ticket; });
    if (original == m_drop_grants.end())
        return Error::from_errno(EACCES);
    if (origin_key.has_value() && !original->native_reference.has_value())
        (void)m_grants.issue_native_reference(document, *original, profile_data, *origin_key);
    return m_grants.duplicate_read_grant(document, ticket);
}
}
