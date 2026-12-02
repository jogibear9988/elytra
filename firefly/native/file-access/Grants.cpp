#include "Grants.h"

#include <AK/ByteString.h>
#include <AK/CharacterTypes.h>
#include <AK/Function.h>
#include <AK/HashTable.h>
#include <AK/IntrusiveList.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/LexicalPath.h>
#include <AK/NumericLimits.h>
#include <AK/Random.h>
#include <AK/ScopeGuard.h>
#include <AK/Utf8View.h>
#include <LibCore/System.h>
#include <errno.h>

#ifdef AK_OS_WINDOWS
#include "WindowsFiles.h"
#include <AK/Hex.h>
#include <LibCrypto/Hash/Hash.h>
#else
#include <AK/Time.h>
#include <algorithm>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef AK_OS_MACOS
#include <sys/clonefile.h>
#elif defined(AK_OS_LINUX)
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif
#endif

namespace Firefly {

static constexpr size_t max_private_path_components = 64;
// Recursive filesystem walks visit the bucket root as well as each component.
static constexpr size_t private_bucket_walk_depth = max_private_path_components + 1;

#ifndef AK_OS_WINDOWS
static ErrorOr<String> descriptor_path(int fd);
#endif

struct FileAccessGrants::Cursor {
    AK_ALLOC_WITH_KMALLOC;

public:
    Document owner;
    String directory_token;
#ifdef AK_OS_WINDOWS
    NonnullOwnPtr<WindowsFileAccess::DirectoryCursor> stream;
#else
    DIR* stream;

    ~Cursor()
    {
        closedir(stream);
    }
#endif
};

struct FileAccessGrants::SaveTarget {
    AK_ALLOC_WITH_KMALLOC;

public:
    NonnullOwnPtr<Core::File> parent;
    ByteString name;
};

struct FileAccessGrants::PrivateBucket : RefCounted<PrivateBucket> {
    PrivateBucket(
        NonnullOwnPtr<Core::File> directory, NonnullOwnPtr<Core::File> parent, ByteString name)
        : directory(move(directory))
        , parent(move(parent))
        , name(move(name))
    {
    }

    ErrorOr<void> check_growth(u64 bytes, size_t new_entries = 0) const;

    ErrorOr<NonnullOwnPtr<Core::File>> open_locator(
        ReadonlySpan<String>, Kind, bool writable = false) const;

    ErrorOr<bool> is_same_bucket(PrivateBucket const&) const;

    NonnullOwnPtr<Core::File> directory;
    NonnullOwnPtr<Core::File> parent;
    ByteString name;
};

struct FileAccessGrants::EntryFile : RefCounted<EntryFile> {
    EntryFile(NonnullOwnPtr<Core::File> descriptor, OwnPtr<Core::File> parent, ByteString name)
        : descriptor(move(descriptor))
        , parent(move(parent))
        , name(move(name))
    {
        if (this->parent)
            native_files().append(*this);
    }

    ~EntryFile()
    {
        if (parent)
            native_files().remove(*this);
    }

    static ErrorOr<NonnullRefPtr<EntryFile>> acquire(NonnullOwnPtr<Core::File>, bool native_file);
    static ErrorOr<Vector<NonnullRefPtr<EntryFile>>> entries_under(Core::File const& directory);
    static ErrorOr<RefPtr<EntryFile>> find_at(
        Core::File const& directory, StringView name, Core::File const& file);
    ErrorOr<bool> matches_original_name() const;

    NonnullOwnPtr<Core::File> descriptor;
    OwnPtr<Core::File> parent;
    ByteString name;
    bool removed { false };

private:
    // These are live file capabilities on the browser application thread.
    // The registry holds no authority after the last grant has been released.
    IntrusiveListNode<EntryFile> m_native_node;

    static IntrusiveList<&EntryFile::m_native_node>& native_files()
    {
        static IntrusiveList<&EntryFile::m_native_node> files;
        return files;
    }
};

Core::File& FileAccessGrants::Entry::descriptor() const
{
    return *file->descriptor;
}

struct FileAccessGrants::WriteSequence : RefCounted<WriteSequence> {
    WriteSequence(ByteString name, WriterLock mode, NonnullOwnPtr<Core::File> parent,
        NonnullOwnPtr<Core::File> current, String version)
        : name(move(name))
        , mode(mode)
        , parent(move(parent))
        , current(move(current))
        , version(move(version))
    {
        active().append(*this);
    }

    ~WriteSequence()
    {
        active().remove(*this);
        unlock(*current);
    }

    static ErrorOr<NonnullRefPtr<WriteSequence>> acquire(ByteString const&, WriterLock,
        NonnullOwnPtr<Core::File> parent, NonnullOwnPtr<Core::File> original);

    static ErrorOr<void> check_no_active_writer(Core::File const&);

    static ErrorOr<void> lock(Core::File const& file, WriterLock mode)
    {
#ifdef AK_OS_WINDOWS
        return WindowsFileAccess::lock_file(file, mode == WriterLock::Exclusive);
#else
        auto operation = mode == WriterLock::Exclusive ? LOCK_EX : LOCK_SH;
        if (flock(file.fd(), operation | LOCK_NB) < 0)
            return Error::from_errno(errno == EWOULDBLOCK ? ENOLCK : errno);
        return {};
#endif
    }

    static void unlock(Core::File const& file)
    {
#ifdef AK_OS_WINDOWS
        WindowsFileAccess::unlock_file(file);
#else
        (void)flock(file.fd(), LOCK_UN);
#endif
    }

    ByteString name;
    WriterLock mode;
    NonnullOwnPtr<Core::File> parent;
    NonnullOwnPtr<Core::File> current;
    Optional<String> version;

private:
    // The browser dispatches filesystem operations for windows and workers on
    // its application thread. The list shares authority across their providers
    // for the lifetime of the staged writers.
    IntrusiveListNode<WriteSequence> m_active_node;

    static IntrusiveList<&WriteSequence::m_active_node>& active()
    {
        static IntrusiveList<&WriteSequence::m_active_node> sequences;
        return sequences;
    }
};

struct FileAccessGrants::Writer {
    AK_ALLOC_WITH_KMALLOC;

public:
    Document owner;
    String entry_token;
    NonnullRefPtr<WriteSequence> sequence;
    NonnullOwnPtr<Core::File> file;
    ByteString temporary_name;
    RefPtr<PrivateBucket> private_bucket;
    u64 copy_size { 0 };
    u64 copied { 0 };
    Optional<String> copy_revision;

    ~Writer()
    {
        if (temporary_name.is_empty())
            return;
#ifdef AK_OS_WINDOWS
        (void)WindowsFileAccess::discard_stage(*file);
#else
        (void)unlinkat(sequence->parent->fd(), temporary_name.characters(), 0);
#endif
    }
};

struct FileAccessGrants::ReadSnapshot {
    AK_ALLOC_WITH_KMALLOC;

public:
    Document owner;
    String file_token;
    FileVersion version;
    OwnPtr<Core::File> writer;
    NonnullOwnPtr<Core::File> reader;
    u64 copied { 0 };
};

struct FileAccessGrants::SyncAccess {
    AK_ALLOC_WITH_KMALLOC;

public:
    SyncAccess(Document owner, String file_token, NonnullOwnPtr<Core::File> file,
        NonnullRefPtr<PrivateBucket> bucket, bool writable)
        : owner(owner)
        , file_token(move(file_token))
        , file(move(file))
        , bucket(move(bucket))
        , writable(writable)
    {
        active().append(*this);
    }

    ~SyncAccess()
    {
        active().remove(*this);
        WriteSequence::unlock(*file);
    }

    // Only synchronous handles in the same nonexclusive mode may coexist.
    // The browser application thread coordinates all window and worker providers.
    static ErrorOr<void> check_compatible_lock(Core::File const&, Optional<bool> shared_writable);

    Document owner;
    String file_token;
    NonnullOwnPtr<Core::File> file;
    NonnullRefPtr<PrivateBucket> bucket;
    bool writable;

private:
    IntrusiveListNode<SyncAccess> m_active_node;

    static IntrusiveList<&SyncAccess::m_active_node>& active()
    {
        static IntrusiveList<&SyncAccess::m_active_node> handles;
        return handles;
    }
};

FileAccessGrants::FileAccessGrants() = default;
FileAccessGrants::~FileAccessGrants() = default;

bool FileAccessGrants::supported()
{
    return true;
}

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::remember(Document owner, StringView name,
    Kind kind, NonnullOwnPtr<Core::File> file, bool writable, RefPtr<PrivateBucket> bucket,
    Optional<Vector<String>> private_path)
{
    auto display_name = TRY(String::from_utf8(name));
    auto entry_file = TRY(EntryFile::acquire(move(file), kind == Kind::File && !bucket));
    auto token = new_token();
    TRY(m_entries.try_set(token,
        Entry { owner, kind, move(entry_file), writable, false, display_name, move(bucket),
            private_path, {} }));
    return Handle { move(token), move(display_name), kind, move(private_path), {} };
}

ErrorOr<FileAccessGrants::Entry const*> FileAccessGrants::lookup(
    Document owner, String const& token, bool require_read) const
{
    auto it = m_entries.find(token);
    if (it == m_entries.end() || it->value.owner != owner || (require_read && !it->value.readable))
        return Error::from_errno(EACCES);
    if (it->value.file->removed)
        return Error::from_errno(ENOENT);
    return &it->value;
}

ErrorOr<FileAccessGrants::Entry const*> FileAccessGrants::lookup(
    Document owner, String const& token, Kind kind) const
{
    auto entry = TRY(lookup(owner, token));
    if (entry->kind != kind)
        return Error::from_errno(kind == Kind::Directory ? ENOTDIR : EISDIR);
    return entry;
}

#ifndef AK_OS_WINDOWS
static ErrorOr<NonnullOwnPtr<Core::File>> open_entry(
    int parent, StringView name, FileAccessGrants::Kind kind, bool writable = false)
{
    // Refuse special files before opening and validate again on the actual
    // descriptor. O_NOFOLLOW prevents a final-component symlink substitution.
    auto path = ByteString { name };
    struct stat metadata {};
    if (fstatat(parent, path.characters(), &metadata, AT_SYMLINK_NOFOLLOW) < 0)
        return Error::from_errno(errno);
    auto matches_kind = [&](mode_t mode) {
        return kind == FileAccessGrants::Kind::Directory ? S_ISDIR(mode) : S_ISREG(mode);
    };

    if (!matches_kind(metadata.st_mode)) {
        if (kind == FileAccessGrants::Kind::Directory)
            return Error::from_errno(ENOTDIR);
        return Error::from_errno(S_ISDIR(metadata.st_mode) ? EISDIR : EINVAL);
    }

    auto directory_flag = kind == FileAccessGrants::Kind::Directory ? O_DIRECTORY : 0;
    auto access = writable ? O_RDWR : O_RDONLY;
    auto fd = openat(
        parent, path.characters(), access | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | directory_flag);
    if (fd < 0)
        return Error::from_errno(errno);
    ArmedScopeGuard close_on_error = [&] { (void)Core::System::close(fd); };
    auto opened = TRY(Core::System::fstat(fd));
    if (!matches_kind(opened.st_mode) || metadata.st_dev != opened.st_dev
        || metadata.st_ino != opened.st_ino)
        return Error::from_errno(EAGAIN);

    auto file = TRY(Core::File::adopt_fd(
        fd, writable ? Core::File::OpenMode::ReadWrite : Core::File::OpenMode::Read));
    close_on_error.disarm();
    return file;
}

static bool identical(struct stat const& left, struct stat const& right)
{
    return left.st_dev == right.st_dev && left.st_ino == right.st_ino;
}

ErrorOr<bool> FileAccessGrants::PrivateBucket::is_same_bucket(PrivateBucket const& other) const
{
    return identical(
        TRY(Core::System::fstat(directory->fd())), TRY(Core::System::fstat(other.directory->fd())));
}

ErrorOr<NonnullOwnPtr<Core::File>> FileAccessGrants::PrivateBucket::open_locator(
    ReadonlySpan<String> components, Kind kind, bool writable) const
{
    if (components.is_empty())
        return open_entry(directory->fd(), "."sv, Kind::Directory);

    // Callers validate the path components before opening or storing a locator.
    // Rewalk from the bucket with NOFOLLOW so a staged rename never leaves a
    // second handle pinned to the old file, including across broker instances.
    OwnPtr<Core::File> parent;
    auto descriptor = directory->fd();
    for (size_t index = 0; index + 1 < components.size(); ++index) {
        parent = TRY(
            open_entry(descriptor, components[index].bytes_as_string_view(), Kind::Directory));
        descriptor = parent->fd();
    }

    return open_entry(descriptor, components.last().bytes_as_string_view(), kind, writable);
}

static ErrorOr<ByteBuffer> read_at(int fd, u64 offset, size_t count)
{
    auto buffer = TRY(ByteBuffer::create_uninitialized(count));
    size_t used = 0;
    while (used < count) {
        auto amount
            = pread(fd, buffer.data() + used, count - used, static_cast<off_t>(offset + used));
        if (amount < 0 && errno == EINTR)
            continue;
        if (amount < 0)
            return Error::from_errno(errno);
        if (amount == 0)
            break;
        used += static_cast<size_t>(amount);
    }

    buffer.resize(used);
    return buffer;
}
#endif

#ifdef AK_OS_WINDOWS
ErrorOr<bool> FileAccessGrants::PrivateBucket::is_same_bucket(PrivateBucket const& other) const
{
    return WindowsFileAccess::is_same_entry(*directory, *other.directory);
}

ErrorOr<NonnullOwnPtr<Core::File>> FileAccessGrants::PrivateBucket::open_locator(
    ReadonlySpan<String> components, Kind kind, bool writable) const
{
    auto current = TRY(WindowsFileAccess::duplicate(*directory));
    for (size_t index = 0; index < components.size(); ++index) {
        auto name = components[index].bytes_as_string_view();
        bool last = index + 1 == components.size();
        if (last && writable)
            current = TRY(WindowsFileAccess::open_writable_child(*current, name, false));
        else
            current
                = TRY(WindowsFileAccess::open_child(*current, name, last ? kind : Kind::Directory));
    }

    return current;
}
#endif

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::admit(
    Document owner, StringView path, Kind kind, bool writable)
{
#ifdef AK_OS_WINDOWS
    if (!owner.namespace_id || !owner.local_id)
        return Error::from_errno(EINVAL);
    if (m_entries.size() >= max_grants)
        return Error::from_errno(ENOSPC);

    auto file = TRY(WindowsFileAccess::open_absolute(path, kind));
    TRY(check_public_directory(file->fd()));
    auto canonical = TRY(WindowsFileAccess::path(*file));
    return remember(owner, LexicalPath::basename(canonical.to_byte_string()), kind, move(file),
        writable && kind == Kind::Directory);
#else
    if (!owner.namespace_id || !owner.local_id || !path.starts_with('/') || path.length() > 4096
        || path.contains('\0'))
        return Error::from_errno(EINVAL);
    if (m_entries.size() >= max_grants)
        return Error::from_errno(ENOSPC);

    while (path.length() > 1 && path.ends_with('/'))
        path = path.substring_view(0, path.length() - 1);
    auto file = TRY(open_entry(AT_FDCWD, path, kind));
    TRY(check_public_directory(file->fd()));
    return remember(
        owner, LexicalPath::basename(path), kind, move(file), writable && kind == Kind::Directory);
#endif
}

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::admit_save(Document owner, StringView path)
{
#ifdef AK_OS_WINDOWS
    if (!owner.namespace_id || !owner.local_id || path.length() > 4096 || path.contains('\0'))
        return Error::from_errno(EINVAL);
    if (m_entries.size() >= max_grants)
        return Error::from_errno(ENOSPC);

    auto normalized = path.replace("\\"sv, "/"sv, ReplaceMode::All);
    auto bytes = normalized.view();
    auto separator = bytes.find_last('/');
    if (!separator.has_value() || *separator < 2 || *separator + 1 == bytes.length())
        return Error::from_errno(EINVAL);
    auto name = bytes.substring_view(*separator + 1);
    auto parent_path = bytes.substring_view(0, max(*separator, size_t { 3 }));
    auto parent = TRY(WindowsFileAccess::open_absolute(parent_path, Kind::Directory));
    TRY(check_public_directory(parent->fd()));
    if (TRY(WindowsFileAccess::child_is_within(
            *parent, name, m_private_area.bytes_as_string_view())))
        return Error::from_errno(EACCES);
    auto destination = TRY(WindowsFileAccess::open_writable_child(*parent, name, true));
    TRY(check_public_directory(destination->fd()));
    auto target = TRY(adopt_nonnull_own_or_enomem(
        new (nothrow) SaveTarget { move(parent), ByteString { name } }));
    auto handle = TRY(remember(owner, name, Kind::File, move(destination), true));
    auto stored = m_save_targets.try_set(handle.token, move(target));
    if (stored.is_error()) {
        release(owner, handle.token);
        return stored.release_error();
    }

    return handle;
#else
    if (!owner.namespace_id || !owner.local_id || !path.starts_with('/') || path.ends_with('/')
        || path.length() > 4096 || path.contains('\0'))
        return Error::from_errno(EINVAL);
    if (m_entries.size() >= max_grants)
        return Error::from_errno(ENOSPC);

    auto separator = path.find_last('/').value();
    auto name = path.substring_view(separator + 1);
    if (name == "."sv || name == ".."sv || name.length() > 255 || !Utf8View { name }.validate())
        return Error::from_errno(EINVAL);
    auto parent_path = path.substring_view(0, max(separator, size_t { 1 }));
    auto parent = TRY(open_entry(AT_FDCWD, parent_path, Kind::Directory));
    TRY(check_public_directory(parent->fd()));
    return admit_saved_file(owner, name, move(parent), true);
#endif
}

static ErrorOr<NonnullOwnPtr<Core::File>> duplicate_file(Core::File const& file)
{
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::duplicate(file);
#else
    auto fd = fcntl(file.fd(), F_DUPFD_CLOEXEC, 0);
    if (fd < 0)
        return Error::from_errno(errno);
    ArmedScopeGuard close = [&] { (void)Core::System::close(fd); };
    auto duplicate = TRY(Core::File::adopt_fd(fd, Core::File::OpenMode::Read));
    close.disarm();
    return duplicate;
#endif
}

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::duplicate_read_grant(
    Document owner, String const& token)
{
    auto entry = TRY(lookup(owner, token));
    if (m_entries.size() >= max_grants)
        return Error::from_errno(ENOSPC);
    auto file = TRY(duplicate_file(entry->descriptor()));
    // Keep the display name alive if adding an entry relocates the table.
    auto name = entry->name;
    auto reference = entry->native_reference;
    auto handle = TRY(remember(owner, name.bytes_as_string_view(), entry->kind, move(file)));
    m_entries.find(handle.token)->value.native_reference = reference;
    handle.native_reference = move(reference);
    return handle;
}

#ifndef AK_OS_WINDOWS
ErrorOr<FileAccessGrants::Handle> FileAccessGrants::admit_saved_file(Document owner,
    StringView name, NonnullOwnPtr<Core::File> parent, bool create, RefPtr<PrivateBucket> bucket,
    Optional<Vector<String>> private_path)
{
    auto target = TRY(adopt_nonnull_own_or_enomem(
        new (nothrow) SaveTarget { move(parent), ByteString { name } }));

    auto file = open_entry(target->parent->fd(), name, Kind::File);
    if (create && file.is_error() && file.error().is_errno() && file.error().code() == ENOENT) {
        if (bucket)
            TRY(bucket->check_growth(0, 1));
        auto fd = openat(target->parent->fd(), target->name.characters(),
            O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0 && errno != EEXIST)
            return Error::from_errno(errno);
        if (fd < 0) {
            file = open_entry(target->parent->fd(), name, Kind::File);
        } else {
            ArmedScopeGuard close_on_error = [&] { (void)Core::System::close(fd); };
            file = Core::File::adopt_fd(fd, Core::File::OpenMode::ReadWrite);
            if (!file.is_error())
                close_on_error.disarm();
        }
    }

    if (file.is_error())
        return file.release_error();

    return remember_saved_file(
        owner, name, file.release_value(), move(target), move(bucket), move(private_path));
}
#endif

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::remember_saved_file(Document owner,
    StringView name, NonnullOwnPtr<Core::File> file, NonnullOwnPtr<SaveTarget> target,
    RefPtr<PrivateBucket> bucket, Optional<Vector<String>> private_path)
{
    bool origin_private = !!bucket;
    auto handle = TRY(
        remember(owner, name, Kind::File, move(file), true, move(bucket), move(private_path)));
    if (origin_private)
        return handle;

    auto stored = m_save_targets.try_set(handle.token, move(target));
    if (stored.is_error()) {
        release(owner, handle.token);
        return stored.release_error();
    }

    return handle;
}

ErrorOr<FileAccessGrants::Writer*> FileAccessGrants::lookup_writer(
    Document owner, String const& token)
{
    auto it = m_writers.find(token);
    if (it == m_writers.end() || it->value->owner != owner)
        return Error::from_errno(EACCES);
    return it->value.ptr();
}

static ErrorOr<FileAccessGrants::FileVersion> file_version_for(Core::File const& file)
{
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::version(file);
#else
    auto status = TRY(Core::System::fstat(file.fd()));
    if (status.st_size < 0)
        return Error::from_errno(EIO);
#ifdef AK_OS_MACOS
    auto modified = status.st_mtimespec;
    auto changed = status.st_ctimespec;
#else
    auto modified = status.st_mtim;
    auto changed = status.st_ctim;
#endif
    auto fingerprint = TRY(String::formatted("{}:{}:{}:{}:{}:{}:{}", status.st_dev, status.st_ino,
        status.st_size, modified.tv_sec, modified.tv_nsec, changed.tv_sec, changed.tv_nsec));
    return FileAccessGrants::FileVersion { move(fingerprint),
        UnixDateTime::from_unix_timespec(modified).milliseconds_since_epoch(),
        static_cast<u64>(status.st_size) };
#endif
}

static ErrorOr<bool> same_file_descriptor(Core::File const& left, Core::File const& right)
{
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::is_same_entry(left, right);
#else
    return identical(TRY(Core::System::fstat(left.fd())), TRY(Core::System::fstat(right.fd())));
#endif
}

ErrorOr<void> FileAccessGrants::SyncAccess::check_compatible_lock(
    Core::File const& candidate, Optional<bool> shared_writable)
{
    for (auto const& handle : active()) {
        if (shared_writable.has_value() && *shared_writable == handle.writable)
            continue;
        if (TRY(same_file_descriptor(candidate, *handle.file)))
            return Error::from_errno(ENOLCK);
    }

    return {};
}

ErrorOr<void> FileAccessGrants::WriteSequence::check_no_active_writer(Core::File const& candidate)
{
    for (auto const& writer : active()) {
        if (TRY(same_file_descriptor(candidate, *writer.current)))
            return Error::from_errno(ENOLCK);
    }

    return {};
}

ErrorOr<NonnullRefPtr<FileAccessGrants::WriteSequence>> FileAccessGrants::WriteSequence::acquire(
    ByteString const& name, WriterLock mode, NonnullOwnPtr<Core::File> parent,
    NonnullOwnPtr<Core::File> original)
{
    TRY(SyncAccess::check_compatible_lock(*original, {}));
    auto version = TRY(file_version_for(*original)).fingerprint;
    if (mode == WriterLock::Siloed) {
        for (auto& sequence : active()) {
            if (sequence.mode != WriterLock::Siloed || sequence.name != name)
                continue;
            if (!TRY(same_file_descriptor(*sequence.parent, *parent)))
                continue;
            if (sequence.version != version)
                return Error::from_errno(EAGAIN);
            return NonnullRefPtr { sequence };
        }
    }

    TRY(lock(*original, mode));
    ArmedScopeGuard unlock_on_error = [&] { unlock(*original); };
    auto sequence = TRY(adopt_nonnull_ref_or_enomem(
        new (nothrow) WriteSequence { name, mode, move(parent), move(original), move(version) }));
    unlock_on_error.disarm();
    return sequence;
}

ErrorOr<String> FileAccessGrants::begin_write(
    Document owner, String const& token, bool keep_existing_data, WriterLock lock)
{
    auto writer = TRY(start_write(owner, token, keep_existing_data, lock));
    while (!TRY(prepare_write(owner, writer))) { }
    return writer;
}

ErrorOr<String> FileAccessGrants::start_write(
    Document owner, String const& token, bool keep_existing_data, WriterLock lock)
{
    auto entry = TRY(lookup(owner, token, Kind::File));
    auto target = m_save_targets.find(token);
    if (!entry->writable || (!entry->private_bucket && target == m_save_targets.end()))
        return Error::from_errno(EACCES);
    if (m_writers.size() >= max_cursors)
        return Error::from_errno(ENOSPC);
    for (auto const& writer : m_writers) {
        if (writer.value->entry_token != token)
            continue;
        auto active_mode = writer.value->sequence->mode;
        if (lock == WriterLock::Exclusive || active_mode == WriterLock::Exclusive)
            return Error::from_errno(ENOLCK);
        if (lock != WriterLock::Siloed || active_mode != WriterLock::Siloed)
            return Error::from_errno(EBUSY);
    }

    // Private handles already carry a checked path within a held bucket.
    auto basename = entry->private_bucket ? entry->private_path->last().to_byte_string()
                                          : target->value->name;
    auto writer_token = new_token();
    auto name = TRY(String::formatted(".elytra-file-{}", writer_token)).to_byte_string();
#ifdef AK_OS_WINDOWS
    auto parent = entry->private_bucket
        ? TRY(entry->private_bucket->open_locator(
              entry->private_path->span().slice(0, entry->private_path->size() - 1),
              Kind::Directory))
        : TRY(WindowsFileAccess::duplicate(*target->value->parent));
    if (!entry->private_bucket)
        TRY(check_public_directory(parent->fd()));

    auto original = TRY(WindowsFileAccess::open_writable_child(*parent, basename.view(), false));
    if (!entry->private_bucket
        && !TRY(WindowsFileAccess::is_same_entry(entry->descriptor(), *original)))
        return Error::from_errno(EAGAIN);
#else
    auto parent = entry->private_bucket
        ? TRY(entry->private_bucket->open_locator(
              entry->private_path->span().slice(0, entry->private_path->size() - 1),
              Kind::Directory))
        : TRY(open_entry(target->value->parent->fd(), "."sv, Kind::Directory));
    if (faccessat(parent->fd(), basename.characters(), W_OK, AT_EACCESS) < 0)
        return Error::from_errno(errno);

    bool exclusive = lock == WriterLock::Exclusive;
    auto original = TRY(open_entry(parent->fd(), basename.view(), Kind::File, exclusive));
    if (!entry->private_bucket) {
        TRY(check_public_directory(parent->fd()));
        if (!identical(TRY(Core::System::fstat(original->fd())),
                TRY(Core::System::fstat(entry->descriptor().fd()))))
            return Error::from_errno(EAGAIN);
    }
#endif

    auto sequence = TRY(WriteSequence::acquire(basename, lock, move(parent), move(original)));

    u64 copy_size = 0;
    if (keep_existing_data) {
#ifdef AK_OS_WINDOWS
        copy_size = TRY(WindowsFileAccess::size(*sequence->current));
#else
        auto metadata = TRY(Core::System::fstat(sequence->current->fd()));
        if (metadata.st_size < 0)
            return Error::from_errno(EIO);
        copy_size = static_cast<u64>(metadata.st_size);
#endif
    }

    // Reserve room for the staging entry and any existing data before creating it.
    if (entry->private_bucket)
        TRY(entry->private_bucket->check_growth(copy_size, 1));

    auto copy_revision = copy_size ? sequence->version : Optional<String> {};
    if (copy_size && !copy_revision.has_value())
        return Error::from_errno(EAGAIN);

#ifdef AK_OS_WINDOWS
    auto file
        = TRY(WindowsFileAccess::create_stage(*sequence->parent, name.view(), *sequence->current));
    ArmedScopeGuard unlink_on_error = [&] { (void)WindowsFileAccess::discard_stage(*file); };
#else
    auto parent_fd = sequence->parent->fd();
    auto fd = openat(
        parent_fd, name.characters(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return Error::from_errno(errno);

    // Until the Writer is registered, the stack owns the descriptor and temporary name.
    ArmedScopeGuard unlink_on_error = [&] { (void)unlinkat(parent_fd, name.characters(), 0); };
    ArmedScopeGuard close_on_error = [&] { (void)Core::System::close(fd); };
    auto file = TRY(Core::File::adopt_fd(fd, Core::File::OpenMode::ReadWrite));
    close_on_error.disarm();
#endif

    auto* writer = new (nothrow) Writer { owner, token, move(sequence), move(file), move(name),
        entry->private_bucket, copy_size, 0, move(copy_revision) };
    if (!writer)
        return Error::from_errno(ENOMEM);
    unlink_on_error.disarm();
    TRY(m_writers.try_set(writer_token, adopt_own(*writer)));
    return writer_token;
}

#ifndef AK_OS_WINDOWS
static bool is_zero_filled(ReadonlyBytes bytes)
{
    return std::all_of(bytes.begin(), bytes.end(), [](u8 byte) { return byte == 0; });
}
#endif

ErrorOr<bool> FileAccessGrants::prepare_write(Document owner, String const& token)
{
    auto writer = TRY(lookup_writer(owner, token));
    if (writer->copied == writer->copy_size)
        return true;

    ArmedScopeGuard discard = [&] { m_writers.remove(token); };
    auto const& original = *writer->sequence->current;
    if (TRY(file_version_for(original)).fingerprint != *writer->copy_revision)
        return Error::from_errno(EAGAIN);

    auto count = min<u64>(max_read_size, writer->copy_size - writer->copied);
    if (writer->private_bucket)
        TRY(writer->private_bucket->check_growth(count));
#ifdef AK_OS_WINDOWS
    auto bytes = TRY(WindowsFileAccess::read(original, writer->copied, count));
#else
    auto bytes = TRY(read_at(original.fd(), writer->copied, count));
#endif
    if (bytes.size() != count
        || TRY(file_version_for(original)).fingerprint != *writer->copy_revision)
        return Error::from_errno(EAGAIN);
#ifndef AK_OS_WINDOWS
    if (is_zero_filled(bytes.bytes())) {
        // Extend the logical size now so origin-private quota counts this range
        // while other writes can run between preparation steps.
        auto end = writer->copied + count;
        TRY(writer->file->truncate(static_cast<size_t>(end)));
        TRY(writer->file->seek(static_cast<i64>(end), SeekMode::SetPosition));
    } else
#endif
        TRY(writer->file->write_until_depleted(bytes.bytes()));

    writer->copied += count;
    discard.disarm();
    return writer->copied == writer->copy_size;
}

ErrorOr<void> FileAccessGrants::write(
    Document owner, String const& token, u64 offset, ReadonlyBytes bytes)
{
    auto writer = TRY(lookup_writer(owner, token));
    if (writer->copied != writer->copy_size)
        return Error::from_errno(EBUSY);
#ifdef AK_OS_WINDOWS
    if (bytes.size() > max_read_size
        || offset > static_cast<u64>(NumericLimits<i64>::max()) - bytes.size())
        return Error::from_errno(EINVAL);

    if (bytes.is_empty()) {
        if (offset > TRY(WindowsFileAccess::size(*writer->file)))
            return truncate(owner, token, offset);
        return {};
    }

    if (writer->private_bucket) {
        auto size = TRY(WindowsFileAccess::size(*writer->file));
        if (offset + bytes.size() > size)
            TRY(writer->private_bucket->check_growth(offset + bytes.size() - size));
    }

    ArmedScopeGuard discard = [&] { m_writers.remove(token); };
    TRY(writer->file->seek(static_cast<i64>(offset), SeekMode::SetPosition));
    TRY(writer->file->write_until_depleted(bytes));
    discard.disarm();
    return {};
#else
    if (bytes.size() > max_read_size
        || offset > static_cast<u64>(NumericLimits<off_t>::max()) - bytes.size())
        return Error::from_errno(EINVAL);

    if (bytes.is_empty()) {
        auto size = static_cast<u64>(TRY(Core::System::fstat(writer->file->fd())).st_size);
        if (offset > size)
            return truncate(owner, token, offset);
        return {};
    }

    if (writer->private_bucket) {
        auto size = static_cast<u64>(TRY(Core::System::fstat(writer->file->fd())).st_size);
        auto end = offset + bytes.size();
        if (end > size)
            TRY(writer->private_bucket->check_growth(end - size));
    }

    // Once a staged write fails, a later close must not publish a partial chunk.
    ArmedScopeGuard discard_on_error = [&] { m_writers.remove(token); };
    size_t written = 0;
    while (written < bytes.size()) {
        auto amount = pwrite(writer->file->fd(), bytes.data() + written, bytes.size() - written,
            static_cast<off_t>(offset + written));
        if (amount < 0 && errno == EINTR)
            continue;
        if (amount <= 0)
            return Error::from_errno(amount < 0 ? errno : EIO);
        written += static_cast<size_t>(amount);
    }

    discard_on_error.disarm();
    return {};
#endif
}

ErrorOr<void> FileAccessGrants::truncate(Document owner, String const& token, u64 size)
{
    auto writer = TRY(lookup_writer(owner, token));
    if (writer->copied != writer->copy_size)
        return Error::from_errno(EBUSY);
#ifdef AK_OS_WINDOWS
    if (size > static_cast<u64>(NumericLimits<i64>::max()))
        return Error::from_errno(EINVAL);

    if (writer->private_bucket) {
        auto current = TRY(WindowsFileAccess::size(*writer->file));
        if (size > current)
            TRY(writer->private_bucket->check_growth(size - current));
    }

    ArmedScopeGuard discard = [&] { m_writers.remove(token); };
    TRY(writer->file->truncate(static_cast<size_t>(size)));
    discard.disarm();
    return {};
#else
    if (size > static_cast<u64>(NumericLimits<off_t>::max()))
        return Error::from_errno(EINVAL);
    if (writer->private_bucket) {
        auto current = static_cast<u64>(TRY(Core::System::fstat(writer->file->fd())).st_size);
        if (size > current)
            TRY(writer->private_bucket->check_growth(size - current));
    }

    if (ftruncate(writer->file->fd(), static_cast<off_t>(size)) < 0) {
        auto error = Error::from_errno(errno);
        m_writers.remove(token);
        return error;
    }

    return {};
#endif
}

ErrorOr<void> FileAccessGrants::finish_write(Document owner, String const& token, bool commit)
{
    auto writer = TRY(lookup_writer(owner, token));
    ArmedScopeGuard retire = [&] { m_writers.remove(token); };
    if (!commit) {
#ifdef AK_OS_WINDOWS
        TRY(WindowsFileAccess::discard_stage(*writer->file));
        writer->temporary_name = {};
#endif
        return {};
    }

    if (writer->copied != writer->copy_size)
        return Error::from_errno(EBUSY);

    auto entry = m_entries.find(writer->entry_token);
    VERIFY(entry != m_entries.end());
    auto& sequence = *writer->sequence;
    if (!sequence.version.has_value())
        return Error::from_errno(EAGAIN);

    // Keep an OS lock on the published inode while sibling stages are open.
    // The writable grant needs its own descriptor after the replacement.
    OwnPtr<Core::File> published;
    ArmedScopeGuard unlock_stage = [&] {
        if (published)
            WriteSequence::unlock(*writer->file);
    };

    if (sequence.mode == WriterLock::Siloed) {
        auto duplicate = TRY(duplicate_file(*writer->file));
        TRY(WriteSequence::lock(*writer->file, sequence.mode));
        published = move(duplicate);
    }

#ifdef AK_OS_WINDOWS
    if (writer->private_bucket) {
        auto const& path = *entry->value.private_path;
        auto current_parent = TRY(writer->private_bucket->open_locator(
            path.span().slice(0, path.size() - 1), Kind::Directory));
        if (!TRY(WindowsFileAccess::is_same_entry(*current_parent, *sequence.parent)))
            return Error::from_errno(EAGAIN);
    } else {
        TRY(check_public_directory(sequence.parent->fd()));
    }

    TRY(WindowsFileAccess::publish_stage(
        *writer->file, *sequence.parent, sequence.name.view(), *sequence.version));
#else
    auto parent = sequence.parent->fd();
    auto* name = sequence.name.characters();
    auto original_fd = sequence.current->fd();
    if (writer->private_bucket) {
        auto const& path = *entry->value.private_path;
        auto current_parent = TRY(writer->private_bucket->open_locator(
            path.span().slice(0, path.size() - 1), Kind::Directory));
        if (!identical(
                TRY(Core::System::fstat(current_parent->fd())), TRY(Core::System::fstat(parent))))
            return Error::from_errno(EAGAIN);
    } else {
        TRY(check_public_directory(parent));
    }

    auto original = TRY(Core::System::fstat(original_fd));
    if (fchmod(writer->file->fd(), original.st_mode & 0777) < 0 || fsync(writer->file->fd()) < 0)
        return Error::from_errno(errno);

    auto same_entry = [&](int fd, char const* basename) -> ErrorOr<void> {
        auto opened = TRY(Core::System::fstat(fd));
        struct stat current {};
        if (fstatat(parent, basename, &current, AT_SYMLINK_NOFOLLOW) < 0)
            return Error::from_errno(errno);
        if (opened.st_dev != current.st_dev || opened.st_ino != current.st_ino)
            return Error::from_errno(EAGAIN);
        return {};
    };

    TRY(same_entry(original_fd, name));
    TRY(same_entry(writer->file->fd(), writer->temporary_name.characters()));
    if (TRY(file_version_for(*sequence.current)).fingerprint != *sequence.version)
        return Error::from_errno(EAGAIN);
    if (renameat(parent, writer->temporary_name.characters(), parent, name) < 0)
        return Error::from_errno(errno);
#endif

    writer->temporary_name = {};
    if (published) {
        WriteSequence::unlock(*sequence.current);
        sequence.current = move(writer->file);
        unlock_stage.disarm();
        // Renaming can change the fingerprint. If querying it fails, keep the
        // successful commit and prevent sibling stages from publishing blindly.
        auto version = file_version_for(*sequence.current);
        sequence.version
            = version.is_error() ? Optional<String> {} : version.release_value().fingerprint;
        entry->value.file->descriptor = published.release_nonnull();
    } else {
        entry->value.file->descriptor = move(writer->file);
    }

    return {};
}

#ifndef AK_OS_WINDOWS
static bool is_entry_name(StringView name)
{
    return !name.is_empty() && name != "."sv && name != ".."sv && name.length() <= 255
        && !name.contains('/') && !name.contains('\\') && !name.contains('\0')
        && !name.starts_with(".elytra-file-"sv);
}

static ErrorOr<String> descriptor_path(int fd)
{
    char path[PATH_MAX] {};
#if defined(AK_OS_MACOS)
    if (fcntl(fd, F_GETPATH, path) < 0)
        return Error::from_errno(errno);
    return String::from_utf8(StringView { path, strlen(path) });
#elif defined(AK_OS_LINUX)
    auto link = TRY(String::formatted("/proc/self/fd/{}", fd)).to_byte_string();
    auto length = readlink(link.characters(), path, sizeof(path));
    if (length < 0 || static_cast<size_t>(length) == sizeof(path))
        return Error::from_errno(length < 0 ? errno : ENAMETOOLONG);
    return String::from_utf8(StringView { path, static_cast<size_t>(length) });
#else
    return Error::from_errno(ENOTSUP);
#endif
}

static ErrorOr<void> remove_entry(int parent, char const* name, bool recursive, dev_t volume,
    size_t remaining_depth, size_t& remaining_entries,
    Function<ErrorOr<void>(int)> const& can_enter, Core::File const* expected_source = nullptr)
{
    if (!remaining_depth || !remaining_entries)
        return Error::from_errno(E2BIG);
    --remaining_entries;
    struct stat metadata {};
    if (fstatat(parent, name, &metadata, AT_SYMLINK_NOFOLLOW) < 0) {
        if (!expected_source && errno == ENOENT)
            return {};
        return Error::from_errno(errno);
    }

    if (expected_source && !identical(metadata, TRY(Core::System::fstat(expected_source->fd()))))
        return Error::from_errno(ENOENT);

    if (metadata.st_dev != volume)
        return Error::from_errno(EXDEV);

    bool directory = S_ISDIR(metadata.st_mode);
    if (directory) {
        auto file = TRY(open_entry(
            parent, StringView { name, strlen(name) }, FileAccessGrants::Kind::Directory));
        if (!identical(metadata, TRY(Core::System::fstat(file->fd()))))
            return Error::from_errno(EAGAIN);
        TRY(can_enter(file->fd()));
        if (!recursive) {
            if (unlinkat(parent, name, AT_REMOVEDIR) < 0 && errno != ENOENT)
                return Error::from_errno(errno);
            return {};
        }

        auto* stream = fdopendir(file->fd());
        if (!stream)
            return Error::from_errno(errno);
        (void)file->leak_fd();
        ScopeGuard close = [&] { closedir(stream); };
        for (;;) {
            errno = 0;
            auto* entry = readdir(stream);
            if (!entry) {
                if (errno)
                    return Error::from_errno(errno);
                break;
            }

            StringView child(entry->d_name, strlen(entry->d_name));
            if (child.is_one_of("."sv, ".."sv))
                continue;
            if (child.starts_with(".elytra-file-"sv))
                return Error::from_errno(EBUSY);
            TRY(remove_entry(dirfd(stream), entry->d_name, true, volume, remaining_depth - 1,
                remaining_entries, can_enter));
        }

        struct stat current {};
        if (fstatat(parent, name, &current, AT_SYMLINK_NOFOLLOW) < 0)
            return Error::from_errno(errno);
        if (!identical(metadata, current))
            return Error::from_errno(EAGAIN);
    }

    if (unlinkat(parent, name, directory ? AT_REMOVEDIR : 0) < 0 && errno != ENOENT)
        return Error::from_errno(errno);
    return {};
}
#endif

ErrorOr<FileAccessGrants::SyncAccess*> FileAccessGrants::lookup_sync(
    Document owner, String const& token, bool writable)
{
    auto writer = m_sync_access.find(token);
    if (writer == m_sync_access.end() || writer->value->owner != owner)
        return Error::from_errno(EBADF);
    if (writable && !writer->value->writable)
        return Error::from_errno(EROFS);
    return writer->value.ptr();
}

ErrorOr<String> FileAccessGrants::begin_sync(
    Document owner, String const& token, bool writable, bool exclusive)
{
    auto entry = TRY(lookup(owner, token, Kind::File));
    if (!entry->private_bucket)
        return Error::from_errno(EBADF);
    if (m_sync_access.size() >= max_cursors)
        return Error::from_errno(ENOSPC);

    auto file = TRY(
        entry->private_bucket->open_locator(entry->private_path->span(), Kind::File, writable));
    TRY(WriteSequence::check_no_active_writer(*file));
    auto shared_writable = exclusive ? Optional<bool> {} : Optional<bool> { writable };
    TRY(SyncAccess::check_compatible_lock(*file, shared_writable));
    TRY(WriteSequence::lock(*file, exclusive ? WriterLock::Exclusive : WriterLock::Shared));

    auto session = TRY(adopt_nonnull_own_or_enomem(
        new (nothrow) SyncAccess { owner, token, move(file), *entry->private_bucket, writable }));
    auto result = new_token();
    TRY(m_sync_access.try_set(result, move(session)));
    return result;
}

ErrorOr<ByteBuffer> FileAccessGrants::sync_read(
    Document owner, String const& token, u64 offset, size_t count)
{
    auto handle = TRY(lookup_sync(owner, token));
#ifdef AK_OS_WINDOWS
    using Offset = i64;
#else
    using Offset = off_t;
#endif
    constexpr auto maximum_offset = static_cast<u64>(NumericLimits<Offset>::max());
    if (count > max_read_size || offset > maximum_offset)
        return Error::from_errno(EINVAL);
    if (!count)
        return ByteBuffer {};

    // The requested buffer may extend past the native offset range even though
    // the read starts at a valid offset. Check for EOF before asking the OS to seek.
    if (count > maximum_offset - offset) {
        auto size = TRY(sync_size(owner, token));
        if (offset >= size)
            return ByteBuffer {};
        count = min<u64>(count, size - offset);
    }

#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::read(*handle->file, offset, count);
#else
    auto bytes = TRY(ByteBuffer::create_uninitialized(count));
    ssize_t amount;
    do {
        amount = pread(handle->file->fd(), bytes.data(), count, static_cast<Offset>(offset));
    } while (amount < 0 && errno == EINTR);
    if (amount < 0)
        return Error::from_errno(errno);
    bytes.resize(static_cast<size_t>(amount));
    return bytes;
#endif
}

ErrorOr<size_t> FileAccessGrants::sync_write(
    Document owner, String const& token, u64 offset, ReadonlyBytes bytes, Optional<u64> write_end)
{
    auto handle = TRY(lookup_sync(owner, token, true));
#ifdef AK_OS_WINDOWS
    using Offset = i64;
#else
    using Offset = off_t;
#endif
    constexpr auto maximum_offset = static_cast<u64>(NumericLimits<Offset>::max());
    if (bytes.size() > max_read_size || offset > maximum_offset - bytes.size())
        return Error::from_errno(EINVAL);
    auto chunk_end = offset + bytes.size();
    auto end = write_end.value_or(chunk_end);
    if (end < chunk_end || end > maximum_offset)
        return Error::from_errno(EINVAL);

    // Check the full JavaScript write before the first chunk modifies the file.
    // Subsequent calls still check their own growth against the current bucket usage.
    auto length = TRY(sync_size(owner, token));
    if (end > length)
        TRY(handle->bucket->check_growth(end - length));

    if (bytes.is_empty()) {
        if (offset > length)
            TRY(sync_truncate(owner, token, offset));
        return 0;
    }

#ifdef AK_OS_WINDOWS
    TRY(handle->file->seek(static_cast<Offset>(offset), SeekMode::SetPosition));
    return handle->file->write_some(bytes);
#else
    ssize_t written;
    do {
        written
            = pwrite(handle->file->fd(), bytes.data(), bytes.size(), static_cast<Offset>(offset));
    } while (written < 0 && errno == EINTR);
    if (written < 0)
        return Error::from_errno(errno);
    return static_cast<size_t>(written);
#endif
}

ErrorOr<void> FileAccessGrants::sync_truncate(Document owner, String const& token, u64 size)
{
    auto handle = TRY(lookup_sync(owner, token, true));
#ifdef AK_OS_WINDOWS
    if (size > static_cast<u64>(NumericLimits<i64>::max()))
        return Error::from_errno(EINVAL);
    auto length = TRY(WindowsFileAccess::size(*handle->file));
    if (size > length)
        TRY(handle->bucket->check_growth(size - length));
    return handle->file->truncate(static_cast<size_t>(size));
#else
    if (size > static_cast<u64>(NumericLimits<off_t>::max()))
        return Error::from_errno(EINVAL);
    auto length = static_cast<u64>(TRY(Core::System::fstat(handle->file->fd())).st_size);
    if (size > length)
        TRY(handle->bucket->check_growth(size - length));
    if (ftruncate(handle->file->fd(), static_cast<off_t>(size)) < 0)
        return Error::from_errno(errno);
    return {};
#endif
}

ErrorOr<u64> FileAccessGrants::sync_size(Document owner, String const& token)
{
    auto handle = TRY(lookup_sync(owner, token));
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::size(*handle->file);
#else
    return static_cast<u64>(TRY(Core::System::fstat(handle->file->fd())).st_size);
#endif
}

ErrorOr<void> FileAccessGrants::sync_flush(Document owner, String const& token)
{
    auto handle = TRY(lookup_sync(owner, token, true));
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::flush(*handle->file);
#else
    if (fsync(handle->file->fd()) < 0)
        return Error::from_errno(errno);
    return {};
#endif
}

void FileAccessGrants::close_sync(Document owner, String const& token)
{
    auto handle = m_sync_access.find(token);
    if (handle != m_sync_access.end() && handle->value->owner == owner)
        m_sync_access.remove(handle);
}

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::child(
    Document owner, String const& token, StringView name, Kind kind, bool create)
{
    auto parent = TRY(lookup(owner, token, Kind::Directory));
#ifndef AK_OS_WINDOWS
    if (!is_entry_name(name) || !Utf8View { name }.validate())
        return Error::from_errno(EINVAL);
#endif
    if (create && !parent->writable)
        return Error::from_errno(EACCES);
    if (m_entries.size() >= max_grants)
        return Error::from_errno(ENOSPC);

    auto bucket = parent->private_bucket;
    auto private_path = parent->private_path;
    OwnPtr<Core::File> current_parent;

    auto native_reference = parent->native_reference;
    if (native_reference.has_value()) {
        if (native_reference->components.size() >= 64)
            return Error::from_errno(E2BIG);
        TRY(native_reference->components.try_append(TRY(String::from_utf8(name))));
    }

    auto attach_reference = [&](Handle handle) {
        m_entries.find(handle.token)->value.native_reference = native_reference;
        handle.native_reference = move(native_reference);
        return handle;
    };

#ifdef AK_OS_WINDOWS
    if (bucket) {
        if (private_path->size() >= max_private_path_components)
            return Error::from_errno(E2BIG);
        current_parent = TRY(bucket->open_locator(private_path->span(), Kind::Directory));
        TRY(private_path->try_append(TRY(String::from_utf8(name))));
    } else {
        TRY(check_public_directory(parent->descriptor().fd()));
        if (create
            && TRY(WindowsFileAccess::child_is_within(
                parent->descriptor(), name, m_private_area.bytes_as_string_view())))
            return Error::from_errno(EACCES);
    }

    auto& parent_file = current_parent ? *current_parent : parent->descriptor();
    auto opened = WindowsFileAccess::open_child(parent_file, name, kind, create && !bucket);
    if (bucket && create && opened.is_error() && opened.error().is_errno()
        && opened.error().code() == ENOENT) {
        TRY(bucket->check_growth(0, 1));
        opened = WindowsFileAccess::open_child(parent_file, name, kind, true);
    }

    auto file = TRY(move(opened));
    if (!bucket)
        TRY(check_public_directory(file->fd()));
    auto writable = parent->writable;
    if (!writable || kind == Kind::Directory)
        return attach_reference(TRY(
            remember(owner, name, kind, move(file), writable, move(bucket), move(private_path))));

    auto parent_copy = TRY(WindowsFileAccess::duplicate(parent_file));
    auto target = TRY(adopt_nonnull_own_or_enomem(
        new (nothrow) SaveTarget { move(parent_copy), ByteString { name } }));
    return attach_reference(TRY(remember_saved_file(
        owner, name, move(file), move(target), move(bucket), move(private_path))));
#else
    if (bucket)
        current_parent = TRY(bucket->open_locator(private_path->span(), Kind::Directory));
    auto fd = current_parent ? current_parent->fd() : parent->descriptor().fd();
    if (private_path.has_value()) {
        if (private_path->size() >= max_private_path_components)
            return Error::from_errno(E2BIG);
        TRY(private_path->try_append(TRY(String::from_utf8(name))));
    }

    if (!bucket)
        TRY(check_public_directory(fd));
    auto writable = parent->writable;
    if (writable && kind == Kind::File)
        return attach_reference(
            TRY(admit_saved_file(owner, name, TRY(open_entry(fd, "."sv, Kind::Directory)), create,
                move(bucket), move(private_path))));

    if (create) {
        auto basename = ByteString { name };
        struct stat existing {};
        if (fstatat(fd, basename.characters(), &existing, AT_SYMLINK_NOFOLLOW) < 0) {
            if (errno != ENOENT)
                return Error::from_errno(errno);
            if (bucket)
                TRY(bucket->check_growth(0, 1));
            if (mkdirat(fd, basename.characters(), 0700) < 0 && errno != EEXIST)
                return Error::from_errno(errno);
        }
    }

    auto file = TRY(open_entry(fd, name, kind));
    if (!bucket)
        TRY(check_public_directory(file->fd()));
    return attach_reference(
        TRY(remember(owner, name, kind, move(file), writable, move(bucket), move(private_path))));
#endif
}

ErrorOr<void> FileAccessGrants::remove(
    Document owner, String const& token, StringView name, bool recursive)
{
    auto directory = TRY(lookup(owner, token, Kind::Directory));
    if (!directory->writable)
        return Error::from_errno(EACCES);
    if (!directory->private_bucket)
        return remove_child(directory->descriptor(), name, recursive, false);

    auto current = TRY(
        directory->private_bucket->open_locator(directory->private_path->span(), Kind::Directory));
    return remove_child(*current, name, recursive, true);
}

ErrorOr<void> FileAccessGrants::remove_private_entry(
    Document owner, String const& token, bool recursive)
{
    auto entry = TRY(lookup(owner, token));
    if (!entry->private_bucket || !entry->private_path.has_value())
        return Error::from_errno(ENOTSUP);
    if (!entry->writable)
        return Error::from_errno(EACCES);

    auto components = entry->private_path->span();
    auto const& bucket = *entry->private_bucket;
    if (components.is_empty()) {
        // Removing the OPFS root resets the whole bucket. The held descriptor
        // prevents a stale root from removing a newly created bucket.
        return remove_child(*bucket.parent, bucket.name.view(), true, true, bucket.directory.ptr());
    }

    // Check that the locator still identifies an entry of the handle's kind.
    auto current = TRY(entry->private_bucket->open_locator(components, entry->kind));
    auto parent = TRY(entry->private_bucket->open_locator(
        components.slice(0, components.size() - 1), Kind::Directory));
    return remove_child(
        *parent, components.last().bytes_as_string_view(), recursive, true, current.ptr());
}

#ifndef AK_OS_WINDOWS
static ErrorOr<void> lock_subtree(Core::File const& directory, Core::File const* destination,
    dev_t volume, size_t depth, size_t& remaining, HashTable<ino_t>& locked_inodes,
    Vector<NonnullOwnPtr<Core::File>>& locks, Function<ErrorOr<void>(int)> const& authorize)
{
    if (authorize)
        TRY(authorize(directory.fd()));

    auto metadata = TRY(Core::System::fstat(directory.fd()));
    if (metadata.st_dev != volume
        || (destination && TRY(same_file_descriptor(directory, *destination))))
        return Error::from_errno(EXDEV);

    auto iterator = TRY(open_entry(directory.fd(), "."sv, FileAccessGrants::Kind::Directory));
    auto* stream = fdopendir(iterator->fd());
    if (!stream)
        return Error::from_errno(errno);
    (void)iterator->leak_fd();
    ScopeGuard close = [&] { closedir(stream); };

    for (;;) {
        errno = 0;
        auto* child = readdir(stream);
        if (!child) {
            if (errno)
                return Error::from_errno(errno);
            return {};
        }

        StringView name(child->d_name, strlen(child->d_name));
        if (name.is_one_of("."sv, ".."sv))
            continue;
        if (!depth || !remaining)
            return Error::from_errno(E2BIG);
        --remaining;

        // A live staged writer leaves an internal swap file in its parent.
        if (name.starts_with(".elytra-file-"sv))
            return Error::from_errno(ENOLCK);

        if (fstatat(dirfd(stream), child->d_name, &metadata, AT_SYMLINK_NOFOLLOW) < 0)
            return Error::from_errno(errno);
        if (metadata.st_dev != volume)
            return Error::from_errno(EXDEV);
        // Recursive removal unlinks symlinks without opening their targets.
        // Directory moves still require an entirely regular subtree.
        if (!destination && S_ISLNK(metadata.st_mode))
            continue;
        if (!S_ISDIR(metadata.st_mode) && !S_ISREG(metadata.st_mode))
            return Error::from_errno(EACCES);

        auto kind = S_ISDIR(metadata.st_mode) ? FileAccessGrants::Kind::Directory
                                              : FileAccessGrants::Kind::File;
        auto opened = TRY(open_entry(dirfd(stream), name, kind));
        if (!identical(metadata, TRY(Core::System::fstat(opened->fd()))))
            return Error::from_errno(EAGAIN);
        if (kind == FileAccessGrants::Kind::Directory) {
            TRY(lock_subtree(*opened, destination, volume, depth - 1, remaining, locked_inodes,
                locks, authorize));
        } else if (TRY(locked_inodes.try_set(
                       metadata.st_ino, AK::HashSetExistingEntryBehavior::Keep))
            == AK::HashSetResult::InsertedNewEntry) {
            if (flock(opened->fd(), LOCK_EX | LOCK_NB) < 0)
                return Error::from_errno(errno == EWOULDBLOCK ? ENOLCK : errno);
            TRY(locks.try_append(move(opened)));
        }
    }
}

static ErrorOr<void> move_directory(Core::File const& source_parent, ByteString const& source_name,
    Core::File const& destination, ByteString const& name, size_t remaining_depth,
    Core::File const* expected_source = nullptr, Function<ErrorOr<void>(int)> const& authorize = {})
{
    auto source = TRY(
        open_entry(source_parent.fd(), source_name.view(), FileAccessGrants::Kind::Directory));
    if (expected_source && !TRY(same_file_descriptor(*source, *expected_source)))
        return Error::from_errno(EAGAIN);
    auto metadata = TRY(Core::System::fstat(source->fd()));
    size_t remaining_entries = 4095;
    Vector<NonnullOwnPtr<Core::File>> locks;
    HashTable<ino_t> locked_inodes;
    TRY(lock_subtree(*source, &destination, metadata.st_dev, remaining_depth, remaining_entries,
        locked_inodes, locks, authorize));

    struct stat current {};
    if (fstatat(source_parent.fd(), source_name.characters(), &current, AT_SYMLINK_NOFOLLOW) < 0)
        return Error::from_errno(errno);
    if (!identical(metadata, current))
        return Error::from_errno(EAGAIN);

    // Reject any concurrent destination creation atomically, including an
    // empty directory that plain renameat() would otherwise replace.
#if defined(AK_OS_MACOS)
    if (renameatx_np(source_parent.fd(), source_name.characters(), destination.fd(),
            name.characters(), RENAME_EXCL)
        < 0)
        return Error::from_errno(errno);
#elif defined(AK_OS_LINUX)
    if (renameat2(source_parent.fd(), source_name.characters(), destination.fd(), name.characters(),
            RENAME_NOREPLACE)
        < 0)
        return Error::from_errno(errno);
#else
    return Error::from_errno(ENOTSUP);
#endif
    return {};
}
#endif

ErrorOr<void> FileAccessGrants::move_file(Core::File const& source_parent,
    ByteString const& source_name, Core::File const& destination, ByteString const& name,
    Core::File const* expected_source)
{
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::move_entry(source_parent, source_name.view(), destination,
        name.view(), Kind::File, 0, expected_source);
#else
    auto held_source = TRY(open_entry(source_parent.fd(), source_name.view(), Kind::File, true));
    if (expected_source && !TRY(same_file_descriptor(*held_source, *expected_source)))
        return Error::from_errno(EAGAIN);
    TRY(WriteSequence::lock(*held_source, WriterLock::Exclusive));

    auto target = open_entry(destination.fd(), name.view(), Kind::File, true);
    OwnPtr<Core::File> held_destination;
    if (target.is_error()) {
        auto error = target.release_error();
        if (error.is_errno() && error.code() == EISDIR)
            return Error::from_errno(EEXIST);

        if (!error.is_errno() || error.code() != ENOENT)
            return error;
    } else {
        held_destination = target.release_value();
        if (TRY(same_file_descriptor(*held_source, *held_destination))) {
            // Different hard links to one inode are separate destinations.
            if (TRY(Core::System::fstat(held_source->fd())).st_nlink > 1)
                return Error::from_errno(EEXIST);
        } else {
            TRY(WriteSequence::lock(*held_destination, WriterLock::Exclusive));
        }
    }

    struct stat current {};
    if (fstatat(source_parent.fd(), source_name.characters(), &current, AT_SYMLINK_NOFOLLOW) < 0)
        return Error::from_errno(errno);
    if (!identical(TRY(Core::System::fstat(held_source->fd())), current))
        return Error::from_errno(EAGAIN);
    if (renameat(source_parent.fd(), source_name.characters(), destination.fd(), name.characters())
        < 0)
        return Error::from_errno(errno);
    return {};
#endif
}

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::move_private_entry(Document owner,
    String const& token, Optional<String> const& directory_token,
    Optional<String> const& requested_name)
{
    auto source = TRY(lookup(owner, token));
    if (!source->private_bucket)
        return Error::from_errno(ENOTSUP);
    auto const& source_path = *source->private_path;
    if (source_path.is_empty())
        return Error::from_errno(EXDEV);
    auto kind = source->kind;
    if (!source->writable)
        return Error::from_errno(EACCES);

    auto parent_path = source_path.span().slice(0, source_path.size() - 1);
    auto destination_path = parent_path;
    if (directory_token.has_value()) {
        auto destination = TRY(lookup(owner, *directory_token, Kind::Directory));
        if (!destination->writable || !destination->private_bucket
            || !TRY(source->private_bucket->is_same_bucket(*destination->private_bucket)))
            return Error::from_errno(EACCES);
        destination_path = destination->private_path->span();
    }

    if (destination_path.size() >= max_private_path_components)
        return Error::from_errno(EINVAL);

    auto name = requested_name.value_or(source_path.last());
#ifndef AK_OS_WINDOWS
    auto name_bytes = name.bytes_as_string_view();
    if (!is_entry_name(name_bytes) || !Utf8View { name_bytes }.validate())
        return Error::from_errno(EINVAL);
#endif

    auto source_name = source_path.last().to_byte_string();
    auto destination_name = name.to_byte_string();
    Vector<String> new_path;
    TRY(new_path.try_append(destination_path.data(), destination_path.size()));
    TRY(new_path.try_append(name));
    Vector<String> reply_path;
    TRY(reply_path.try_append(new_path.data(), new_path.size()));
    Handle result { token, name, kind, move(reply_path), {} };

    auto source_parent = TRY(source->private_bucket->open_locator(parent_path, Kind::Directory));
    auto new_parent = TRY(source->private_bucket->open_locator(destination_path, Kind::Directory));
    auto is_same_parent = TRY(same_file_descriptor(*source_parent, *new_parent));
    if (is_same_parent && source_name == destination_name) {
        (void)TRY(source->private_bucket->open_locator(source_path.span(), kind));
        return result;
    }

    if (kind == Kind::File) {
        TRY(move_file(*source_parent, source_name, *new_parent, destination_name));
    } else {
#ifdef AK_OS_WINDOWS
        TRY(WindowsFileAccess::move_entry(*source_parent, source_name.view(), *new_parent,
            destination_name.view(), kind, max_private_path_components - new_path.size()));
#else
        TRY(move_directory(*source_parent, source_name, *new_parent, destination_name,
            max_private_path_components - new_path.size()));
#endif
    }

    // All allocations and lookups precede the rename. Retarget only the
    // moving grant; other serialized handles keep their own old location.
    auto& entry = m_entries.find(token)->value;
    entry.name = move(name);
    entry.private_path = move(new_path);

    return result;
}

struct NativeDirectoryLocation {
    NonnullOwnPtr<Core::File> parent;
    ByteString name;
};

static ErrorOr<NativeDirectoryLocation> native_directory_location(Core::File const& directory)
{
    using Kind = FileAccessGrants::Kind;
#ifdef AK_OS_WINDOWS
    auto path = TRY(WindowsFileAccess::path(directory));
    auto bytes = path.bytes_as_string_view();
    auto separator = bytes.find_last('/');
    if (!separator.has_value() || *separator + 1 == bytes.length())
        return Error::from_errno(EXDEV);
    auto parent = TRY(WindowsFileAccess::open_absolute(
        bytes.substring_view(0, max(*separator, size_t { 3 })), Kind::Directory));
    return NativeDirectoryLocation { move(parent),
        ByteString { bytes.substring_view(*separator + 1) } };
#else
    auto path = TRY(descriptor_path(directory.fd()));
    auto bytes = path.bytes_as_string_view();
    if (bytes == "/"sv)
        return Error::from_errno(EXDEV);
    auto parent_path = LexicalPath::dirname(bytes);
    auto parent = TRY(open_entry(AT_FDCWD, parent_path.view(), Kind::Directory));
    return NativeDirectoryLocation { move(parent), LexicalPath::basename(bytes) };
#endif
}

ErrorOr<Vector<NonnullRefPtr<FileAccessGrants::EntryFile>>>
FileAccessGrants::EntryFile::entries_under(Core::File const& directory)
{
    Vector<NonnullRefPtr<EntryFile>> entries;
#ifdef AK_OS_WINDOWS
    auto directory_path = TRY(WindowsFileAccess::path(directory));
#else
    auto directory_path = TRY(descriptor_path(directory.fd()));
#endif

    auto prefix = directory_path.bytes_as_string_view();
    for (auto& entry : native_files()) {
        if (entry.removed)
            continue;
#ifdef AK_OS_WINDOWS
        auto within = WindowsFileAccess::is_within(*entry.parent, prefix);
        bool contained = !within.is_error() && within.value();
#else
        auto path = descriptor_path(entry.parent->fd());
        if (path.is_error())
            continue;
        auto bytes = path.value().bytes_as_string_view();
        bool contained
            = bytes == prefix || (bytes.starts_with(prefix) && bytes[prefix.length()] == '/');
#endif
        if (!contained)
            continue;
        auto linked = entry.matches_original_name();
        if (!linked.is_error() && linked.value())
            TRY(entries.try_append(NonnullRefPtr { entry }));
    }

    return entries;
}

ErrorOr<void> FileAccessGrants::remove_native_entry(
    Document owner, String const& token, bool recursive)
{
    auto entry = TRY(lookup(owner, token));
    if (entry->private_bucket)
        return Error::from_errno(ENOTSUP);
    if (!entry->writable)
        return Error::from_errno(EACCES);

    if (entry->kind == Kind::Directory) {
        auto location = TRY(native_directory_location(entry->descriptor()));
        TRY(remove_child(
            *location.parent, location.name.view(), recursive, false, &entry->descriptor()));
    } else {
        auto save_target = m_save_targets.find(token);
        if (save_target == m_save_targets.end())
            return Error::from_errno(EACCES);
        TRY(remove_child(*save_target->value->parent, save_target->value->name.view(), false, false,
            &entry->descriptor()));
    }

    entry->file->removed = true;
    return {};
}

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::move_native_entry(Document owner,
    String const& token, Optional<String> const& directory_token,
    Optional<String> const& requested_name)
{
    auto source = TRY(lookup(owner, token));
    if (source->private_bucket)
        return Error::from_errno(ENOTSUP);
    auto kind = source->kind;
    auto save_target = m_save_targets.find(token);
    if (!source->writable || (kind == Kind::File && save_target == m_save_targets.end()))
        return Error::from_errno(EACCES);

    OwnPtr<Core::File> directory_parent;
    Core::File const* source_parent = nullptr;
    ByteString source_name;
    if (kind == Kind::File) {
        source_parent = save_target->value->parent.ptr();
        source_name = save_target->value->name;
    } else {
        auto location = TRY(native_directory_location(source->descriptor()));
        source_name = move(location.name);
        directory_parent = move(location.parent);
        source_parent = directory_parent.ptr();
    }

    TRY(check_public_directory(source_parent->fd()));

    Entry const* destination = nullptr;
    if (directory_token.has_value()) {
        destination = TRY(lookup(owner, *directory_token, Kind::Directory));
    } else {
        // A selected file grants access to that file. Creating or replacing
        // another name also needs a directory grant for its parent.
        for (auto const& candidate : m_entries) {
            auto const& entry = candidate.value;
            if (entry.owner == owner && entry.kind == Kind::Directory && entry.readable
                && entry.writable && !entry.private_bucket
                && TRY(same_file_descriptor(entry.descriptor(), *source_parent))) {
                destination = &entry;
                break;
            }
        }
    }

    if (!destination || !destination->writable || destination->private_bucket)
        return Error::from_errno(EACCES);
    TRY(check_public_directory(destination->descriptor().fd()));

    auto name = requested_name.value_or(source->name);
    auto destination_name = name.to_byte_string();
#ifndef AK_OS_WINDOWS
    if (!is_entry_name(destination_name.view()) || !Utf8View { destination_name.view() }.validate())
        return Error::from_errno(EINVAL);
#endif

    auto same_parent = TRY(same_file_descriptor(destination->descriptor(), *source_parent));
    if (same_parent && destination_name == source_name) {
#ifdef AK_OS_WINDOWS
        auto current = TRY(WindowsFileAccess::open_child(*source_parent, source_name.view(), kind));
#else
        auto current = TRY(open_entry(source_parent->fd(), source_name.view(), kind));
#endif
        if (!TRY(same_file_descriptor(*current, source->descriptor())))
            return Error::from_errno(EAGAIN);
        return Handle { token, source->name, kind, {}, source->native_reference };
    }

    Optional<NativeReference> reference;
    Optional<NativeReference> reply_reference;
    if (destination->native_reference.has_value()) {
        auto const& base = *destination->native_reference;
        if (base.components.size() >= 64)
            return Error::from_errno(EINVAL);
        auto copy_reference = [&]() -> ErrorOr<NativeReference> {
            NativeReference copy { base.ticket, {} };
            TRY(copy.components.try_append(base.components.data(), base.components.size()));
            TRY(copy.components.try_append(name));
            return copy;
        };

        reference = TRY(copy_reference());
        reply_reference = TRY(copy_reference());
    }

    auto& entry = m_entries.find(token)->value;
    if (kind == Kind::File) {
        auto new_parent = TRY(duplicate_file(destination->descriptor()));
        auto state_parent = TRY(duplicate_file(*new_parent));
        auto file = TRY(duplicate_file(source->descriptor()));
        auto moved_file = TRY(adopt_nonnull_ref_or_enomem(
            new (nothrow) EntryFile { move(file), move(state_parent), destination_name }));

        TRY(move_file(
            *source_parent, source_name, *new_parent, destination_name, &source->descriptor()));

        // Existing aliases keep their selected file but gain no authority over
        // replacements at the destination of this moved grant.
        entry.file = move(moved_file);
        auto& save = *save_target->value;
        save.parent = move(new_parent);
        save.name = move(destination_name);
    } else {
#ifdef AK_OS_WINDOWS
        TRY(WindowsFileAccess::move_entry(*source_parent, source_name.view(),
            destination->descriptor(), destination_name.view(), kind, 64, &source->descriptor(),
            m_private_area.bytes_as_string_view()));
#else
        TRY(move_directory(*source_parent, source_name, destination->descriptor(), destination_name,
            64, &source->descriptor(), [&](int fd) { return check_public_directory(fd); }));
#endif
    }

    entry.name = name;
    entry.native_reference = move(reference);
    return Handle { token, move(name), kind, {}, move(reply_reference) };
}

ErrorOr<void> FileAccessGrants::remove_child(Core::File const& directory, StringView name,
    bool recursive, bool private_entry, Core::File const* expected_source) const
{
    if (!is_entry_name(name) || !Utf8View { name }.validate())
        return Error::from_errno(EINVAL);
    if (!private_entry)
        TRY(check_public_directory(directory.fd()));

    auto kind = Kind::File;
#ifdef AK_OS_WINDOWS
    auto opened = WindowsFileAccess::open_child(directory, name, kind);
    if (opened.is_error() && opened.error().is_errno() && opened.error().code() == EISDIR) {
        kind = Kind::Directory;
        opened = WindowsFileAccess::open_child(directory, name, kind);
    }
#else
    auto fd = directory.fd();
    auto basename = ByteString { name };
    struct stat metadata {};
    if (fstatat(fd, basename.characters(), &metadata, AT_SYMLINK_NOFOLLOW) < 0)
        return Error::from_errno(errno);

    if (!S_ISDIR(metadata.st_mode) && !S_ISREG(metadata.st_mode))
        return Error::from_errno(EACCES);
    if (S_ISDIR(metadata.st_mode))
        kind = Kind::Directory;
    auto opened = open_entry(fd, name, kind);
#endif
    auto selected = TRY(move(opened));

    if (expected_source && !TRY(same_file_descriptor(*selected, *expected_source)))
        return Error::from_errno(ENOENT);
#ifndef AK_OS_WINDOWS
    if (!identical(metadata, TRY(Core::System::fstat(selected->fd()))))
        return Error::from_errno(EAGAIN);
#endif

    RefPtr<EntryFile> native_file;
    Vector<NonnullRefPtr<EntryFile>> descendants;
    if (!private_entry && kind == Kind::Directory && recursive)
        descendants = TRY(EntryFile::entries_under(*selected));
    if (!private_entry && kind == Kind::File) {
#ifdef AK_OS_WINDOWS
        auto selected_path = TRY(WindowsFileAccess::path(*selected));
        auto selected_name = LexicalPath::basename(selected_path.bytes_as_string_view());
        native_file = TRY(EntryFile::find_at(directory, selected_name.view(), *selected));
#else
        native_file = TRY(EntryFile::find_at(directory, name, *selected));
#endif
    }

    auto remaining_depth = private_entry ? private_bucket_walk_depth : size_t { 64 };
#ifdef AK_OS_WINDOWS
    auto protected_area = private_entry ? StringView {} : m_private_area.bytes_as_string_view();
    auto result = WindowsFileAccess::remove_entry(
        directory, name, recursive, private_entry, protected_area, *selected, remaining_depth);
#else
    auto volume = TRY(Core::System::fstat(fd)).st_dev;
    Function<ErrorOr<void>(int)> can_enter = [&](int directory_fd) -> ErrorOr<void> {
        if (private_entry)
            return {};
        return check_public_directory(directory_fd);
    };
    // Hold locks acquired during preflight until the namespace mutation finishes.
    Vector<NonnullOwnPtr<Core::File>> locks;
    if (kind == Kind::Directory && (recursive || private_entry)) {
        // OPFS checks descendant locks before rejecting a nonempty directory.
        size_t remaining = 4095;
        HashTable<ino_t> locked_inodes;
        auto preflight = lock_subtree(*selected, nullptr, volume, remaining_depth - 1, remaining,
            locked_inodes, locks, can_enter);
        if (!recursive && preflight.is_error() && preflight.error().is_errno()
            && preflight.error().code() == E2BIG)
            return Error::from_errno(ENOTEMPTY);
        TRY(move(preflight));
    } else if (kind == Kind::File) {
        TRY(WriteSequence::lock(*selected, WriterLock::Exclusive));
    }

    size_t remaining_entries = 4096;
    auto result = remove_entry(fd, basename.characters(), recursive, volume, remaining_depth,
        remaining_entries, can_enter, selected.ptr());
#endif

    if (native_file && !result.is_error())
        native_file->removed = true;
    for (auto const& descendant : descendants) {
        if (result.is_error()) {
            // The filesystem may fail partway through recursion. Retire only
            // tracked entries whose original directory name has changed.
            auto linked = descendant->matches_original_name();
            if (linked.is_error() || linked.value())
                continue;
        }

        descendant->removed = true;
    }

    return result;
}

ErrorOr<bool> FileAccessGrants::is_same_entry(
    Document owner, String const& left, String const& right) const
{
    auto a = TRY(lookup(owner, left, false));
    auto b = TRY(lookup(owner, right, false));
    if (static_cast<bool>(a->private_bucket) != static_cast<bool>(b->private_bucket))
        return false;
    if (a->private_bucket)
        return a->kind == b->kind && a->private_path == b->private_path
            && TRY(a->private_bucket->is_same_bucket(*b->private_bucket));

#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::is_same_entry(a->descriptor(), b->descriptor());
#else
    return identical(TRY(Core::System::fstat(a->descriptor().fd())),
        TRY(Core::System::fstat(b->descriptor().fd())));
#endif
}

ErrorOr<Optional<Vector<String>>> FileAccessGrants::resolve(
    Document owner, String const& token, String const& descendant_token) const
{
    auto directory = TRY(lookup(owner, token, Kind::Directory));
    auto descendant = TRY(lookup(owner, descendant_token));
    if (static_cast<bool>(directory->private_bucket)
        != static_cast<bool>(descendant->private_bucket))
        return Optional<Vector<String>> {};
    if (directory->private_bucket) {
        auto parent = directory->private_path->span();
        auto child = descendant->private_path->span();
        if (child.size() < parent.size()
            || !TRY(directory->private_bucket->is_same_bucket(*descendant->private_bucket)))
            return Optional<Vector<String>> {};
        for (size_t index = 0; index < parent.size(); ++index) {
            if (parent[index] != child[index])
                return Optional<Vector<String>> {};
        }

        Vector<String> relative;
        for (auto const& component : child.slice(parent.size()))
            TRY(relative.try_append(component));
        return Optional<Vector<String>> { move(relative) };
    }

#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::resolve(
        directory->descriptor(), descendant->descriptor(), descendant->kind);
#else
    auto identity = TRY(Core::System::fstat(descendant->descriptor().fd()));
    if (identical(TRY(Core::System::fstat(directory->descriptor().fd())), identity))
        return Optional<Vector<String>> { Vector<String> {} };

    auto root = TRY(descriptor_path(directory->descriptor().fd()));
    auto path = TRY(descriptor_path(descendant->descriptor().fd()));
    auto prefix = TRY(String::formatted("{}{}", root, root.ends_with('/') ? ""sv : "/"sv));
    if (!path.starts_with_bytes(prefix.bytes_as_string_view()))
        return Optional<Vector<String>> {};

    // Treat the OS path as a hint. Only return components that can be walked from the authorized
    // directory descriptor and still identify the actual descendant descriptor.
    auto parts = path.bytes_as_string_view().substring_view(prefix.byte_count()).split_view('/');
    if (parts.is_empty() || parts.size() > 64)
        return Optional<Vector<String>> {};

    Vector<String> relative;
    auto current = TRY(open_entry(directory->descriptor().fd(), "."sv, Kind::Directory));
    for (size_t index = 0; index < parts.size(); ++index) {
        auto name = parts[index];
        if (!is_entry_name(name))
            return Optional<Vector<String>> {};
        auto kind = index + 1 == parts.size() ? descendant->kind : Kind::Directory;
        auto opened = open_entry(current->fd(), name, kind);
        if (opened.is_error())
            return Optional<Vector<String>> {};
        current = opened.release_value();
        TRY(relative.try_append(TRY(String::from_utf8(name))));
    }

    if (!identical(TRY(Core::System::fstat(current->fd())), identity))
        return Optional<Vector<String>> {};
    return Optional<Vector<String>> { move(relative) };
#endif
}

static constexpr u64 private_storage_quota = 64 * 1024 * 1024;
static constexpr size_t private_storage_entry_limit = 4095;

#ifndef AK_OS_WINDOWS
static ErrorOr<void> measure_bucket(
    int fd, dev_t volume, size_t depth, size_t& allowance, u64& bytes)
{
    if (!depth)
        return Error::from_errno(E2BIG);
    auto directory = TRY(open_entry(fd, "."sv, FileAccessGrants::Kind::Directory));
    auto* stream = fdopendir(directory->fd());
    if (!stream)
        return Error::from_errno(errno);
    (void)directory->leak_fd();
    ScopeGuard close = [&] { closedir(stream); };
    for (;;) {
        errno = 0;
        auto* entry = readdir(stream);
        if (!entry) {
            if (errno)
                return Error::from_errno(errno);
            return {};
        }

        StringView name(entry->d_name, strlen(entry->d_name));
        if (name.is_one_of("."sv, ".."sv))
            continue;
        if (!allowance)
            return Error::from_errno(E2BIG);
        --allowance;
        struct stat metadata {};
        if (fstatat(dirfd(stream), entry->d_name, &metadata, AT_SYMLINK_NOFOLLOW) < 0) {
            if (errno == ENOENT)
                continue;
            return Error::from_errno(errno);
        }

        if (metadata.st_dev != volume)
            return Error::from_errno(EXDEV);
        if (S_ISDIR(metadata.st_mode)) {
            auto child = open_entry(dirfd(stream), name, FileAccessGrants::Kind::Directory);
            if (child.is_error())
                return child.release_error();
            if (!identical(metadata, TRY(Core::System::fstat(child.value()->fd()))))
                return Error::from_errno(EAGAIN);
            TRY(measure_bucket(child.value()->fd(), volume, depth - 1, allowance, bytes));
        } else if (S_ISREG(metadata.st_mode)) {
            auto size = static_cast<u64>(metadata.st_size);
            if (size > bytes)
                return Error::from_errno(ENOSPC);
            bytes -= size;
        }
    }
}

#endif

ErrorOr<void> FileAccessGrants::PrivateBucket::check_growth(u64 growth, size_t new_entries) const
{
    if (growth > private_storage_quota || new_entries > private_storage_entry_limit)
        return Error::from_errno(ENOSPC);
    auto bytes = private_storage_quota - growth;
    auto entries = private_storage_entry_limit - new_entries;
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::measure_bucket(*directory, private_bucket_walk_depth, entries, bytes);
#else
    auto volume = TRY(Core::System::fstat(directory->fd())).st_dev;
    return measure_bucket(directory->fd(), volume, private_bucket_walk_depth, entries, bytes);
#endif
}

#ifndef AK_OS_WINDOWS
static ErrorOr<NonnullOwnPtr<Core::File>> open_private_directory(
    int parent, StringView name, bool create = true)
{
    if (create) {
        auto basename = ByteString { name };
        if (mkdirat(parent, basename.characters(), 0700) < 0 && errno != EEXIST)
            return Error::from_errno(errno);
    }

    auto directory = TRY(open_entry(parent, name, FileAccessGrants::Kind::Directory));
    auto status = TRY(Core::System::fstat(directory->fd()));
    if (status.st_uid != geteuid() || (status.st_mode & 0077))
        return Error::from_errno(EACCES);
    return directory;
}
#endif

static ErrorOr<NonnullOwnPtr<Core::File>> open_profile_file_area(
    StringView profile_data, bool create)
{
    using Kind = FileAccessGrants::Kind;
#ifdef AK_OS_WINDOWS
    auto profile = TRY(WindowsFileAccess::open_absolute(profile_data, Kind::Directory));
    return WindowsFileAccess::open_private_directory(*profile, "ElytraOriginFiles"sv, create);
#else
    auto profile = TRY(open_entry(AT_FDCWD, profile_data, Kind::Directory));
    return open_private_directory(profile->fd(), "ElytraOriginFiles"sv, create);
#endif
}

ErrorOr<void> FileAccessGrants::ensure_private_area(StringView profile_data)
{
    (void)TRY(open_profile_file_area(profile_data, true));
    return {};
}

ErrorOr<u64> FileAccessGrants::private_usage(StringView profile_data, StringView bucket_key)
{
#ifndef AK_OS_WINDOWS
    if (!is_entry_name(bucket_key))
        return Error::from_errno(EINVAL);
#endif

    auto measured = [&]() -> ErrorOr<u64> {
        auto entries = private_storage_entry_limit;
        auto remaining = private_storage_quota;
        auto private_area = TRY(open_profile_file_area(profile_data, false));
#ifdef AK_OS_WINDOWS
        auto bucket
            = TRY(WindowsFileAccess::open_private_directory(*private_area, bucket_key, false));
        auto result = WindowsFileAccess::measure_bucket(
            *bucket, private_bucket_walk_depth, entries, remaining);
#else
        auto bucket = TRY(open_private_directory(private_area->fd(), bucket_key, false));
        auto status = TRY(Core::System::fstat(bucket->fd()));
        auto result = measure_bucket(
            bucket->fd(), status.st_dev, private_bucket_walk_depth, entries, remaining);
#endif
        if (result.is_error()) {
            if (result.error().is_errno() && result.error().code() == ENOSPC)
                return private_storage_quota;
            return result.release_error();
        }

        return private_storage_quota - remaining;
    }();
    if (measured.is_error() && measured.error().is_errno() && measured.error().code() == ENOENT)
        return 0;
    return measured;
}

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::admit_private(
    Document owner, StringView profile_data, StringView bucket_key)
{
    return reopen_private(owner, profile_data, bucket_key, {}, Kind::Directory);
}

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::reopen_private(Document owner,
    StringView profile_data, StringView bucket_key, Vector<String> const& components, Kind kind)
{
    if (components.size() > max_private_path_components
        || (components.is_empty() && kind != Kind::Directory))
        return Error::from_errno(EINVAL);
    if (m_entries.size() >= max_grants)
        return Error::from_errno(ENOSPC);

#ifndef AK_OS_WINDOWS
    if (!is_entry_name(bucket_key))
        return Error::from_errno(EINVAL);
    for (auto const& component : components) {
        auto name = component.bytes_as_string_view();
        if (!is_entry_name(name) || !Utf8View { name }.validate())
            return Error::from_errno(EINVAL);
    }
#endif

    auto private_area = TRY(open_profile_file_area(profile_data, true));
#ifdef AK_OS_WINDOWS
    auto bucket_directory
        = TRY(WindowsFileAccess::open_private_directory(*private_area, bucket_key, true));
#else
    auto bucket_directory = TRY(open_private_directory(private_area->fd(), bucket_key));
#endif

    // Resolve the authenticated locator with directory descriptors. Reopening
    // consumes a grant only for the final entry.
    auto bucket = TRY(try_make_ref_counted<PrivateBucket>(
        move(bucket_directory), move(private_area), ByteString { bucket_key }));
    Vector<String> path;
    TRY(path.try_extend(components));
    auto name = components.is_empty() ? ""sv : components.last().bytes_as_string_view();
    if (kind == Kind::Directory) {
        auto directory = TRY(bucket->open_locator(components.span(), kind));
        return remember(owner, name, kind, move(directory), true, move(bucket), move(path));
    }

    auto parent = TRY(
        bucket->open_locator(components.span().slice(0, components.size() - 1), Kind::Directory));
#ifdef AK_OS_WINDOWS
    auto file = TRY(WindowsFileAccess::open_child(*parent, name, Kind::File));
    auto target = TRY(adopt_nonnull_own_or_enomem(
        new (nothrow) SaveTarget { move(parent), ByteString { name } }));
    return remember_saved_file(owner, name, move(file), move(target), move(bucket), move(path));
#else
    return admit_saved_file(owner, name, move(parent), false, move(bucket), move(path));
#endif
}

static constexpr size_t max_reference_record_size = 64 * 1024;

static ErrorOr<NonnullOwnPtr<Core::File>> reference_subdirectory(
    Core::File const& parent, StringView name, bool create)
{
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::open_private_directory(parent, name, create);
#else
    return open_private_directory(parent.fd(), name, create);
#endif
}

static ErrorOr<NonnullOwnPtr<Core::File>> permission_subdirectory(
    Core::File const& parent, String const& component, bool create)
{
#ifdef AK_OS_WINDOWS
    // NTFS directories can be case-sensitive even though the browser's metadata
    // directory is not. Keep approvals for differently spelled entries distinct.
    auto digest = Crypto::Hash::digest(Crypto::Hash::HashKind::SHA256, component.bytes());
    auto key = encode_hex(digest.bytes());
    return reference_subdirectory(parent, key.view(), create);
#else
    return reference_subdirectory(parent, component.bytes_as_string_view(), create);
#endif
}

static ErrorOr<NonnullOwnPtr<Core::File>> native_reference_directory(
    StringView profile_data, StringView origin_key, bool create)
{
#ifndef AK_OS_WINDOWS
    if (!is_entry_name(origin_key))
        return Error::from_errno(EINVAL);
#endif
    auto area = TRY(open_profile_file_area(profile_data, create));
    auto references = TRY(reference_subdirectory(*area, ".native-references"sv, create));
    return reference_subdirectory(*references, origin_key, create);
}

static bool valid_reference_ticket(StringView value)
{
    if (value.length() != 36)
        return false;
    for (size_t i = 0; i < value.length(); ++i) {
        auto c = value[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-')
                return false;
        } else if (!is_ascii_hex_digit(c)) {
            return false;
        }
    }

    return true;
}

enum class RememberedAccess : u8 {
    None,
    Read,
    Write,
};

static ErrorOr<NonnullOwnPtr<Core::File>> open_reference_metadata(
    Core::File const& directory, StringView name)
{
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::open_metadata(directory, name, false);
#else
    return open_entry(directory.fd(), name, FileAccessGrants::Kind::File);
#endif
}

static ErrorOr<u64> reference_metadata_size(Core::File const& file)
{
#ifdef AK_OS_WINDOWS
    return WindowsFileAccess::size(file);
#else
    auto metadata = TRY(Core::System::fstat(file.fd()));
    if (metadata.st_uid != geteuid() || (metadata.st_mode & 0077) || metadata.st_size < 0)
        return Error::from_errno(EACCES);
    return static_cast<u64>(metadata.st_size);
#endif
}

static ErrorOr<void> write_reference_metadata(
    Core::File const& directory, StringView name, ReadonlyBytes bytes)
{
#ifdef AK_OS_WINDOWS
    auto file = TRY(WindowsFileAccess::open_metadata(directory, name, true));
    ArmedScopeGuard rollback = [&] { (void)WindowsFileAccess::discard_stage(*file); };
    if (!bytes.is_empty())
        TRY(file->write_until_depleted(bytes));
    TRY(WindowsFileAccess::flush(*file));
#else
    auto filename = ByteString { name };
    auto fd = openat(directory.fd(), filename.characters(),
        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return Error::from_errno(errno);
    ArmedScopeGuard rollback = [&] { (void)unlinkat(directory.fd(), filename.characters(), 0); };
    ArmedScopeGuard close = [&] { (void)Core::System::close(fd); };
    auto file = TRY(Core::File::adopt_fd(fd, Core::File::OpenMode::Write));
    close.disarm();
    if (!bytes.is_empty())
        TRY(file->write_until_depleted(bytes));
    if (fsync(file->fd()) < 0)
        return Error::from_errno(errno);
#endif
    rollback.disarm();
    return {};
}

static ErrorOr<bool> permission_marker(Core::File const& directory, StringView name)
{
    auto file = open_reference_metadata(directory, name);
    if (file.is_error()) {
        if (file.error().is_errno() && file.error().code() == ENOENT)
            return false;
        return file.release_error();
    }

    if (TRY(reference_metadata_size(*file.value())) != 0)
        return Error::from_errno(EACCES);
    return true;
}

static ErrorOr<RememberedAccess> remembered_access(
    Core::File const& origin_directory, FileAccessGrants::NativeReference const& reference)
{
    auto permissions = reference_subdirectory(origin_directory, ".permissions"sv, false);
    if (permissions.is_error()) {
        if (permissions.error().is_errno() && permissions.error().code() == ENOENT)
            return RememberedAccess::None;
        return permissions.release_error();
    }

    auto current = reference_subdirectory(
        *permissions.value(), reference.ticket.bytes_as_string_view(), false);
    auto access = RememberedAccess::None;
    for (size_t depth = 0;; ++depth) {
        if (current.is_error()) {
            if (current.error().is_errno() && current.error().code() == ENOENT)
                return access;
            return current.release_error();
        }

        auto const& directory = *current.value();
        if (TRY(permission_marker(directory, ".elytra-file-write"sv)))
            return RememberedAccess::Write;
        if (TRY(permission_marker(directory, ".elytra-file-read"sv)))
            access = RememberedAccess::Read;
        if (depth == reference.components.size())
            return access;
        current = permission_subdirectory(directory, reference.components[depth], false);
    }
}

// A file picker records the identity of the containing directory and the
// selected basename. Atomic saves may replace that file, but a different
// directory at the same path must never inherit the approval.
static ErrorOr<NonnullOwnPtr<Core::File>> native_reference_anchor(
    Core::File const& file, StringView path, FileAccessGrants::Kind kind)
{
    using Kind = FileAccessGrants::Kind;
#ifdef AK_OS_WINDOWS
    if (kind == Kind::Directory)
        return WindowsFileAccess::duplicate(file);

    auto separator = path.find_last('/');
    if (!separator.has_value() || *separator < 2 || *separator + 1 == path.length())
        return Error::from_errno(EINVAL);
    auto parent = TRY(WindowsFileAccess::open_absolute(
        path.substring_view(0, max(*separator, size_t { 3 })), Kind::Directory));
    auto reopened = TRY(
        WindowsFileAccess::open_child(*parent, path.substring_view(*separator + 1), Kind::File));
    if (!TRY(WindowsFileAccess::is_same_entry(*reopened, file)))
        return Error::from_errno(EAGAIN);
#else
    if (kind == Kind::Directory)
        return open_entry(file.fd(), "."sv, Kind::Directory);

    auto dirname = LexicalPath::dirname(path);
    auto basename = LexicalPath::basename(path);
    auto parent = TRY(open_entry(AT_FDCWD, dirname.view(), Kind::Directory));
    auto reopened = TRY(open_entry(parent->fd(), basename.view(), Kind::File));
    if (!identical(TRY(Core::System::fstat(reopened->fd())), TRY(Core::System::fstat(file.fd()))))
        return Error::from_errno(EAGAIN);
#endif
    return parent;
}

ErrorOr<NonnullRefPtr<FileAccessGrants::EntryFile>> FileAccessGrants::EntryFile::acquire(
    NonnullOwnPtr<Core::File> file, bool native_file)
{
    auto keep_granted_descriptor = [&] {
        return adopt_nonnull_ref_or_enomem(new (nothrow) EntryFile { move(file), {}, {} });
    };

    if (!native_file)
        return keep_granted_descriptor();
#ifdef AK_OS_WINDOWS
    auto path = WindowsFileAccess::path(*file);
#else
    auto path = descriptor_path(file->fd());
#endif
    // Keep descriptor-only grants usable when the filesystem cannot
    // recover or reopen their location.
    if (path.is_error())
        return keep_granted_descriptor();
    auto bytes = path.value().bytes_as_string_view();
    auto anchor = native_reference_anchor(*file, bytes, Kind::File);
    if (anchor.is_error())
        return keep_granted_descriptor();

    auto parent = anchor.release_value();
    auto name = ByteString { LexicalPath::basename(bytes) };
    if (auto existing = TRY(find_at(*parent, name.view(), *file)); existing)
        return existing.release_nonnull();
    return adopt_nonnull_ref_or_enomem(
        new (nothrow) EntryFile { move(file), move(parent), move(name) });
}

ErrorOr<RefPtr<FileAccessGrants::EntryFile>> FileAccessGrants::EntryFile::find_at(
    Core::File const& directory, StringView name, Core::File const& file)
{
    for (auto& entry : native_files()) {
        // An external replacement at this pathname has a different identity.
        // Match both the location and the file already granted to the caller.
        if (!entry.removed && entry.name == name
            && TRY(same_file_descriptor(*entry.parent, directory))
            && TRY(same_file_descriptor(*entry.descriptor, file)))
            return RefPtr { &entry };
    }

    return RefPtr<EntryFile> {};
}

ErrorOr<bool> FileAccessGrants::EntryFile::matches_original_name() const
{
#ifdef AK_OS_WINDOWS
    auto current = WindowsFileAccess::open_child(*parent, name.view(), Kind::File);
#else
    auto current = open_entry(parent->fd(), name.view(), Kind::File);
#endif
    if (current.is_error()) {
        auto error = current.release_error();
        if (error.is_errno()
            && (error.code() == ENOENT || error.code() == EINVAL || error.code() == EISDIR))
            return false;
        return error;
    }

    return same_file_descriptor(*current.value(), *descriptor);
}

ErrorOr<void> FileAccessGrants::issue_native_reference(
    Document owner, Handle& handle, StringView profile_data, StringView origin_key)
{
    auto entry = TRY(lookup(owner, handle.token));
    if (entry->private_bucket || entry->native_reference.has_value())
        return Error::from_errno(EINVAL);
    TRY(check_public_directory(entry->descriptor().fd()));
#ifdef AK_OS_WINDOWS
    auto path = TRY(WindowsFileAccess::path(entry->descriptor()));
#else
    auto path = TRY(descriptor_path(entry->descriptor().fd()));
#endif
    auto anchor = TRY(
        native_reference_anchor(entry->descriptor(), path.bytes_as_string_view(), entry->kind));
    TRY(check_public_directory(anchor->fd()));
    auto directory = TRY(native_reference_directory(profile_data, origin_key, true));
    auto ticket = AK::generate_random_uuid();

    JsonObject metadata;
    metadata.set("version"sv, 1u);
    metadata.set("path"sv, path);
    metadata.set("kind"sv, entry->kind == Kind::File ? "file"sv : "directory"sv);
#ifdef AK_OS_WINDOWS
    metadata.set("identity"sv, TRY(WindowsFileAccess::persistent_identity(*anchor)));
#else
    auto identity = TRY(Core::System::fstat(anchor->fd()));
    metadata.set("device"sv, static_cast<u64>(identity.st_dev));
    metadata.set("inode"sv, static_cast<u64>(identity.st_ino));
#endif
    auto serialized = metadata.serialized();
    if (serialized.byte_count() > max_reference_record_size)
        return Error::from_errno(E2BIG);
    TRY(write_reference_metadata(*directory, ticket.bytes_as_string_view(), serialized.bytes()));

    NativeReference reference { move(ticket), {} };
    m_entries.find(handle.token)->value.native_reference = reference;
    handle.native_reference = move(reference);
    return {};
}

ErrorOr<FileAccessGrants::Handle> FileAccessGrants::reopen_native(Document owner,
    StringView profile_data, StringView origin_key, NativeReference const& reference, Kind kind)
{
    if (!valid_reference_ticket(reference.ticket.bytes_as_string_view())
        || reference.components.size() > 64)
        return Error::from_errno(EINVAL);

    auto directory = TRY(native_reference_directory(profile_data, origin_key, false));
    auto record = TRY(open_reference_metadata(*directory, reference.ticket.bytes_as_string_view()));
    auto length = TRY(reference_metadata_size(*record));
    if (!length || length > max_reference_record_size)
        return Error::from_errno(EACCES);

    auto bytes = TRY(ByteBuffer::create_uninitialized(static_cast<size_t>(length)));
    TRY(record->read_until_filled(bytes.bytes()));
    auto parsed = TRY(JsonValue::from_string(StringView(bytes.bytes())));
    if (!parsed.is_object())
        return Error::from_errno(EINVAL);
    auto const& metadata = parsed.as_object();
    auto path = metadata.get_string("path"sv);
    auto encoded_kind = metadata.get_string("kind"sv);
    if (metadata.get_u32("version"sv).value_or(0) != 1 || !path.has_value()
        || !encoded_kind.has_value()
        || (!encoded_kind->bytes_as_string_view().is_one_of("file"sv, "directory"sv)))
        return Error::from_errno(EINVAL);

    auto root_kind = *encoded_kind == "file"sv ? Kind::File : Kind::Directory;
    if ((reference.components.is_empty() && root_kind != kind)
        || (!reference.components.is_empty() && root_kind != Kind::Directory))
        return Error::from_errno(EINVAL);

    auto current = TRY(admit(owner, path->bytes_as_string_view(), root_kind));
    ArmedScopeGuard release_current = [&] { release(owner, current.token); };
    auto entry = TRY(lookup(owner, current.token));
    auto anchor = TRY(
        native_reference_anchor(entry->descriptor(), path->bytes_as_string_view(), root_kind));
    TRY(check_public_directory(anchor->fd()));
#ifdef AK_OS_WINDOWS
    auto identity = metadata.get_string("identity"sv);
    if (!identity.has_value() || *identity != TRY(WindowsFileAccess::persistent_identity(*anchor)))
        return Error::from_errno(EACCES);
#else
    auto device = metadata.get_u64("device"sv);
    auto inode = metadata.get_u64("inode"sv);
    auto identity = TRY(Core::System::fstat(anchor->fd()));
    if (!device.has_value() || !inode.has_value() || static_cast<u64>(identity.st_dev) != *device
        || static_cast<u64>(identity.st_ino) != *inode)
        return Error::from_errno(EACCES);
#endif

    for (size_t i = 0; i < reference.components.size(); ++i) {
        auto next = TRY(child(owner, current.token, reference.components[i].bytes_as_string_view(),
            i + 1 == reference.components.size() ? kind : Kind::Directory));
        release(owner, current.token);
        current = move(next);
    }

    // Only an explicit browser decision can survive navigation. The opaque
    // serialized reference itself carries no authority to read or change files.
    auto access = TRY(remembered_access(*directory, reference));
    auto& restored = m_entries.find(current.token)->value;
    restored.readable = access != RememberedAccess::None;
    restored.native_reference = reference;
    current.native_reference = reference;
    if (access == RememberedAccess::Write)
        TRY(set_write_permission(owner, current.token, true));
    release_current.disarm();
    return current;
}

bool FileAccessGrants::in_private_area(StringView path) const
{
    auto area = m_private_area.bytes_as_string_view();
    return !area.is_empty()
        && (path == area
            || (path.starts_with(area) && path.length() > area.length()
                && path[area.length()] == '/'));
}

ErrorOr<void> FileAccessGrants::check_public_directory(int fd) const
{
#ifdef AK_OS_WINDOWS
    auto view = TRY(Core::File::adopt_fd(
        fd, Core::File::OpenMode::Read, Core::File::ShouldCloseFileDescriptor::No));
    if (TRY(WindowsFileAccess::is_within(*view, m_private_area.bytes_as_string_view())))
        return Error::from_errno(EACCES);
#else
    if (!m_private_area.is_empty()) {
        auto path = TRY(descriptor_path(fd));
        if (in_private_area(path.bytes_as_string_view()))
            return Error::from_errno(EACCES);
    }
#endif
    return {};
}

ErrorOr<StringView> FileAccessGrants::permission(
    Document owner, String const& token, bool writable) const
{
    auto entry = TRY(lookup(owner, token, false));
    if (!entry->readable)
        return entry->read_denied || (writable && entry->write_denied) ? "denied"sv : "prompt"sv;
    if (!writable || entry->writable)
        return "granted"sv;
    return entry->write_denied ? "denied"sv : "prompt"sv;
}

ErrorOr<String> FileAccessGrants::name(Document owner, String const& token) const
{
    return TRY(lookup(owner, token, false))->name;
}

ErrorOr<String> FileAccessGrants::directory_hint(Document owner, String const& token) const
{
    auto entry = TRY(lookup(owner, token));
    if (entry->private_bucket)
        return Error::from_errno(EACCES);
#ifdef AK_OS_WINDOWS
    auto path = TRY(WindowsFileAccess::path(entry->descriptor()));
#else
    auto path = TRY(descriptor_path(entry->descriptor().fd()));
#endif
    if (entry->kind == Kind::Directory)
        return path;
    auto directory = LexicalPath::dirname(path.to_byte_string());
    return String::from_utf8(directory.view());
}

bool FileAccessGrants::has_native_reference(Document owner, String const& token) const
{
    auto entry = lookup(owner, token, false);
    return !entry.is_error() && entry.value()->native_reference.has_value();
}

ErrorOr<void> FileAccessGrants::remember_permission(Document owner, String const& token,
    StringView profile_data, StringView origin_key, bool writable)
{
    auto entry = TRY(lookup(owner, token));
    if (!entry->native_reference.has_value() || (writable && !entry->writable))
        return Error::from_errno(EACCES);

    auto const& reference = *entry->native_reference;
    auto origin = TRY(native_reference_directory(profile_data, origin_key, false));
    auto record = TRY(open_reference_metadata(*origin, reference.ticket.bytes_as_string_view()));
    if (!TRY(reference_metadata_size(*record)))
        return Error::from_errno(EACCES);
    auto permissions = TRY(reference_subdirectory(*origin, ".permissions"sv, true));
    auto current
        = TRY(reference_subdirectory(*permissions, reference.ticket.bytes_as_string_view(), true));
    for (auto const& component : reference.components)
        current = TRY(permission_subdirectory(*current, component, true));

    auto mode = writable ? ".elytra-file-write"sv : ".elytra-file-read"sv;
    auto result = write_reference_metadata(*current, mode, {});
    if (result.is_error() && result.error().is_errno() && result.error().code() == EEXIST
        && TRY(permission_marker(*current, mode)))
        return {};
    return result;
}

ErrorOr<void> FileAccessGrants::set_read_permission(
    Document owner, String const& token, bool granted)
{
    auto record = m_entries.find(token);
    if (record == m_entries.end() || record->value.owner != owner)
        return Error::from_errno(EACCES);

    if (!record->value.readable) {
        record->value.readable = granted;
        record->value.read_denied = !granted;
    }

    return {};
}

ErrorOr<void> FileAccessGrants::set_write_permission(
    Document owner, String const& token, bool granted)
{
    auto record = m_entries.find(token);
    if (record == m_entries.end() || record->value.owner != owner)
        return Error::from_errno(EACCES);

    auto& entry = record->value;
    if (entry.writable)
        return {};
    if (!granted) {
        entry.write_denied = true;
        return {};
    }

    if (entry.kind == Kind::File) {
#ifdef AK_OS_WINDOWS
        auto path = TRY(WindowsFileAccess::path(entry.descriptor()));
        auto bytes = path.bytes_as_string_view();
        auto separator = bytes.find_last('/').value();
        auto basename = bytes.substring_view(separator + 1);
        auto parent = TRY(WindowsFileAccess::open_absolute(
            bytes.substring_view(0, max(separator, size_t { 3 })), Kind::Directory));
        TRY(check_public_directory(parent->fd()));
        auto current = TRY(WindowsFileAccess::open_writable_child(*parent, basename, false));
        if (!TRY(WindowsFileAccess::is_same_entry(*current, entry.descriptor())))
            return Error::from_errno(EAGAIN);
#else
        auto path = TRY(descriptor_path(entry.descriptor().fd()));
        auto dirname = LexicalPath::dirname(path.to_byte_string());
        auto parent = TRY(open_entry(AT_FDCWD, dirname.view(), Kind::Directory));
        auto basename = LexicalPath::basename(path.to_byte_string());
        auto current = TRY(open_entry(parent->fd(), basename.view(), Kind::File));
        if (!identical(TRY(Core::System::fstat(current->fd())),
                TRY(Core::System::fstat(entry.descriptor().fd()))))
            return Error::from_errno(EAGAIN);
#endif
        auto target = TRY(adopt_nonnull_own_or_enomem(
            new (nothrow) SaveTarget { move(parent), ByteString { basename } }));
        TRY(m_save_targets.try_set(token, move(target)));
    }

    entry.readable = true;
    entry.read_denied = false;
    entry.writable = true;
    entry.write_denied = false;
    return {};
}

#ifdef AK_OS_MACOS
static ErrorOr<OwnPtr<Core::File>> clone_snapshot_file(
    Core::File const& source, Core::File const& area, ByteString const& name)
{
    auto metadata = TRY(Core::System::fstat(source.fd()));
    // File flags can make the clone impossible to unlink. The fallback creates its own metadata.
    if (metadata.st_flags != 0 || !(metadata.st_mode & S_IRUSR)
        || fclonefileat(source.fd(), area.fd(), name.characters(), CLONE_NOOWNERCOPY) < 0)
        return OwnPtr<Core::File> {};

    ArmedScopeGuard rollback = [&] { (void)unlinkat(area.fd(), name.characters(), 0); };
    auto reader = TRY(open_entry(area.fd(), name.view(), FileAccessGrants::Kind::File));
    TRY(Core::System::fchmod(reader->fd(), 0600));
    if (unlinkat(area.fd(), name.characters(), 0) < 0)
        return Error::from_errno(errno);
    rollback.disarm();
    return reader;
}
#endif

ErrorOr<FileAccessGrants::SnapshotHandle> FileAccessGrants::begin_snapshot(
    Document owner, String const& token, StringView profile_data, SnapshotMode mode)
{
    auto entry = TRY(lookup(owner, token, Kind::File));
    if (m_snapshots.size() >= max_cursors)
        return Error::from_errno(ENOSPC);

    auto version = TRY(file_version(owner, token));
    auto area = TRY(open_profile_file_area(profile_data, true));
    auto snapshot_token = new_token();
    auto name = TRY(String::formatted(".snapshot-{}", snapshot_token)).to_byte_string();
    auto remember_snapshot = [&](OwnPtr<Core::File> writer, NonnullOwnPtr<Core::File> reader,
                                 bool cloned) -> ErrorOr<SnapshotHandle> {
        if (cloned) {
            if (TRY(file_version(owner, token)).fingerprint != version.fingerprint
                || TRY(file_version_for(*reader)).size != version.size)
                return Error::from_errno(EAGAIN);
            writer = nullptr;
        }

        auto snapshot = TRY(adopt_nonnull_own_or_enomem(new (nothrow) ReadSnapshot {
            owner, token, version, move(writer), move(reader), cloned ? version.size : 0 }));
        TRY(m_snapshots.try_set(snapshot_token, move(snapshot)));
        return SnapshotHandle { move(snapshot_token), move(version), entry->name, cloned };
    };

    bool cloned = false;
#if defined(AK_OS_MACOS) || defined(AK_OS_LINUX)
    bool prefer_clone = mode == SnapshotMode::PreferClone && version.size > max_read_size
        && !entry->private_bucket;
#else
    (void)mode;
#endif

#ifdef AK_OS_MACOS
    if (prefer_clone) {
        auto reader = TRY(clone_snapshot_file(entry->descriptor(), *area, name));
        if (reader)
            return remember_snapshot({}, reader.release_nonnull(), true);
    }
#endif

#ifdef AK_OS_WINDOWS
    auto writer = TRY(WindowsFileAccess::open_metadata(*area, name.view(), true));
    ArmedScopeGuard rollback = [&] { (void)WindowsFileAccess::discard_stage(*writer); };
    auto reader = TRY(WindowsFileAccess::open_child(*area, name.view(), Kind::File));
    if (!TRY(same_file_descriptor(*writer, *reader)))
        return Error::from_errno(EAGAIN);
    TRY(WindowsFileAccess::discard_stage(*writer));
#else
    auto parent = area->fd();
    auto fd = openat(
        parent, name.characters(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return Error::from_errno(errno);
    ArmedScopeGuard rollback = [&] { (void)unlinkat(parent, name.characters(), 0); };
    ArmedScopeGuard close = [&] { (void)Core::System::close(fd); };
    auto writer = TRY(Core::File::adopt_fd(fd, Core::File::OpenMode::ReadWrite));
    close.disarm();
    auto reader = TRY(open_entry(parent, name.view(), Kind::File));
    if (!TRY(same_file_descriptor(*writer, *reader)))
        return Error::from_errno(EAGAIN);
    if (unlinkat(parent, name.characters(), 0) < 0)
        return Error::from_errno(errno);
#endif
    // Neither descriptor depends on a name that another process can replace.
    rollback.disarm();
#ifdef AK_OS_LINUX
    if (prefer_clone) {
        cloned = ioctl(writer->fd(), FICLONE, entry->descriptor().fd()) == 0;
        if (!cloned)
            TRY(writer->truncate(0));
    }
#endif
    return remember_snapshot(move(writer), move(reader), cloned);
}

ErrorOr<OwnPtr<Core::File>> FileAccessGrants::prepare_snapshot(Document owner, String const& token)
{
    auto position = m_snapshots.find(token);
    if (position == m_snapshots.end() || position->value->owner != owner)
        return Error::from_errno(EACCES);

    ArmedScopeGuard retire = [&] { m_snapshots.remove(token); };
    auto& snapshot = *position->value;
    if (TRY(file_version(owner, snapshot.file_token)).fingerprint != snapshot.version.fingerprint)
        return Error::from_errno(EAGAIN);

    if (snapshot.copied != snapshot.version.size) {
        auto count = min<u64>(max_read_size, snapshot.version.size - snapshot.copied);
        auto bytes = TRY(read(owner, snapshot.file_token, snapshot.copied, count));
        if (bytes.size() != count
            || TRY(file_version(owner, snapshot.file_token)).fingerprint
                != snapshot.version.fingerprint)
            return Error::from_errno(EAGAIN);
        bool zero_range = false;
#ifndef AK_OS_WINDOWS
        // The temporary file starts empty. Seeking over a zero-filled range
        // preserves its contents without allocating those blocks.
        zero_range = is_zero_filled(bytes.bytes());
#endif
        if (zero_range)
            TRY(snapshot.writer->seek(
                static_cast<i64>(snapshot.copied + count), SeekMode::SetPosition));
        else
            TRY(snapshot.writer->write_until_depleted(bytes.bytes()));
        snapshot.copied += count;
    }

    if (snapshot.copied == snapshot.version.size) {
#ifndef AK_OS_WINDOWS
        // A trailing hole must extend the logical size before the reader maps it.
        if (snapshot.writer)
            TRY(snapshot.writer->truncate(static_cast<size_t>(snapshot.version.size)));
#endif
        return move(snapshot.reader);
    }

    retire.disarm();
    return OwnPtr<Core::File> {};
}

void FileAccessGrants::close_snapshot(Document owner, String const& token)
{
    auto position = m_snapshots.find(token);
    if (position != m_snapshots.end() && position->value->owner == owner)
        m_snapshots.remove(position);
}

ErrorOr<FileAccessGrants::FileVersion> FileAccessGrants::file_version(
    Document owner, String const& token) const
{
    auto entry = TRY(lookup(owner, token, Kind::File));
    OwnPtr<Core::File> current;
    if (entry->private_bucket)
        current = TRY(entry->private_bucket->open_locator(entry->private_path->span(), Kind::File));
    auto const& file = current ? *current : entry->descriptor();
    return file_version_for(file);
}

ErrorOr<ByteBuffer> FileAccessGrants::read(
    Document owner, String const& token, u64 offset, size_t count) const
{
    auto entry = TRY(lookup(owner, token, Kind::File));
#ifdef AK_OS_WINDOWS
    if (count > max_read_size || offset > static_cast<u64>(NumericLimits<i64>::max()) - count)
        return Error::from_errno(EINVAL);
    if (entry->private_bucket) {
        auto file
            = TRY(entry->private_bucket->open_locator(entry->private_path->span(), Kind::File));
        return WindowsFileAccess::read(*file, offset, count);
    }

    return WindowsFileAccess::read(entry->descriptor(), offset, count);
#else
    if (count > max_read_size || offset > static_cast<u64>(NumericLimits<off_t>::max()) - count)
        return Error::from_errno(EINVAL);

    if (entry->private_bucket) {
        auto file
            = TRY(entry->private_bucket->open_locator(entry->private_path->span(), Kind::File));
        return read_at(file->fd(), offset, count);
    }

    return read_at(entry->descriptor().fd(), offset, count);
#endif
}

String FileAccessGrants::new_token() const
{
    auto token = AK::generate_random_uuid();
    while (m_entries.contains(token) || m_cursors.contains(token) || m_writers.contains(token)
        || m_sync_access.contains(token) || m_snapshots.contains(token))
        token = AK::generate_random_uuid();
    return token;
}

ErrorOr<String> FileAccessGrants::begin_iteration(Document owner, String const& directory_token)
{
    auto directory = TRY(lookup(owner, directory_token, Kind::Directory));
    if (m_cursors.size() >= max_cursors)
        return Error::from_errno(ENOSPC);

#ifdef AK_OS_WINDOWS
    OwnPtr<Core::File> current;
    if (directory->private_bucket)
        current = TRY(directory->private_bucket->open_locator(
            directory->private_path->span(), Kind::Directory));
    auto stream = TRY(
        WindowsFileAccess::DirectoryCursor::open(current ? *current : directory->descriptor()));
    auto cursor = TRY(
        adopt_nonnull_own_or_enomem(new (nothrow) Cursor { owner, directory_token, move(stream) }));
    auto token = new_token();
    TRY(m_cursors.try_set(token, move(cursor)));
    return token;
#else
    // A fresh directory description gives every iterator its own position.
    auto file = directory->private_bucket
        ? TRY(directory->private_bucket->open_locator(
              directory->private_path->span(), Kind::Directory))
        : TRY(open_entry(directory->descriptor().fd(), "."sv, Kind::Directory));
    auto* stream = fdopendir(file->fd());
    if (!stream)
        return Error::from_errno(errno);
    (void)file->leak_fd();

    auto cursor
        = adopt_nonnull_own_or_enomem(new (nothrow) Cursor { owner, directory_token, stream });
    if (cursor.is_error()) {
        closedir(stream);
        return cursor.release_error();
    }

    auto token = new_token();
    TRY(m_cursors.try_set(token, cursor.release_value()));
    return token;
#endif
}

ErrorOr<FileAccessGrants::DirectoryPage> FileAccessGrants::next_entries(
    Document owner, String const& token, size_t count)
{
    auto it = m_cursors.find(token);
    if (it == m_cursors.end() || it->value->owner != owner)
        return Error::from_errno(EACCES);
    if (count == 0 || count > max_entries_per_page)
        return Error::from_errno(EINVAL);

    DirectoryPage page;
    TRY(page.entries.try_ensure_capacity(count));
#ifdef AK_OS_WINDOWS
    auto directory = TRY(lookup(owner, it->value->directory_token, Kind::Directory));
    if (!directory->private_bucket)
        TRY(check_public_directory(directory->descriptor().fd()));
    ArmedScopeGuard retire = [&] { m_cursors.remove(it); };
    auto& stream = *it->value->stream;
    for (size_t scans = 0; scans < max_scans_per_page && page.entries.size() < count; ++scans) {
        auto entry = TRY(stream.next());
        if (stream.is_done()) {
            page.done = true;
            return page;
        }

        if (!entry.has_value())
            continue;
        if (!directory->private_bucket && !m_private_area.is_empty()) {
            auto candidate = WindowsFileAccess::open_child(
                directory->descriptor(), entry->name.bytes_as_string_view(), entry->kind);
            if (candidate.is_error() || check_public_directory(candidate.value()->fd()).is_error())
                continue;
        }

        page.entries.append({ move(entry->name), entry->kind });
    }
#else
    auto* stream = it->value->stream;
    String public_directory;
    if (!m_private_area.is_empty()
        && !TRY(lookup(owner, it->value->directory_token))->private_bucket)
        public_directory = TRY(descriptor_path(dirfd(stream)));
    // On a hard error retire this cursor rather than retrying after consuming entries.
    ArmedScopeGuard retire = [&] { m_cursors.remove(it); };
    for (size_t scans = 0; scans < max_scans_per_page && page.entries.size() < count; ++scans) {
        errno = 0;
        auto* entry = readdir(stream);
        if (!entry) {
            if (errno)
                return Error::from_errno(errno);
            page.done = true;
            return page;
        }

        StringView name(entry->d_name, strlen(entry->d_name));
        if (!is_entry_name(name))
            continue;
        if (!public_directory.is_empty()) {
            auto path = TRY(String::formatted(
                "{}{}{}", public_directory, public_directory.ends_with('/') ? ""sv : "/"sv, name));
            if (in_private_area(path.bytes_as_string_view()))
                continue;
        }

        struct stat metadata {};
        if (fstatat(dirfd(stream), entry->d_name, &metadata, AT_SYMLINK_NOFOLLOW) < 0) {
            if (errno == ENOENT)
                continue;
            return Error::from_errno(errno);
        }

        if (!S_ISDIR(metadata.st_mode) && !S_ISREG(metadata.st_mode))
            continue;
        if (!Utf8View { name }.validate())
            continue;
        page.entries.append({ TRY(String::from_utf8(name)),
            S_ISDIR(metadata.st_mode) ? Kind::Directory : Kind::File });
    }

#endif
    retire.disarm();
    return page;
}

void FileAccessGrants::close_iteration(Document owner, String const& token)
{
    auto it = m_cursors.find(token);
    if (it != m_cursors.end() && it->value->owner == owner)
        m_cursors.remove(it);
}

bool FileAccessGrants::consume_private_grant(Document owner, String const& token)
{
    auto entry = m_entries.find(token);
    if (entry == m_entries.end() || entry->value.owner != owner || !entry->value.private_bucket)
        return true;
    return !exchange(entry->value.private_grant_consumed, true);
}

void FileAccessGrants::collect_consumed_private_grants()
{
    m_entries.remove_all_matching([&](auto const& token, auto const& entry) {
        if (!entry.private_grant_consumed)
            return false;
        return !any_of(m_writers, [&](auto const& writer) {
            return writer.value->entry_token == token;
        }) && !any_of(m_sync_access, [&](auto const& handle) {
            return handle.value->file_token == token;
        }) && !any_of(m_snapshots, [&](auto const& snapshot) {
            return snapshot.value->file_token == token;
        }) && !any_of(m_cursors, [&](auto const& cursor) {
            return cursor.value->directory_token == token;
        });
    });
}

void FileAccessGrants::release(Document owner, String const& token)
{
    auto it = m_entries.find(token);
    if (it == m_entries.end() || it->value.owner != owner)
        return;
    m_cursors.remove_all_matching(
        [&](auto const&, auto const& cursor) { return cursor->directory_token == token; });
    m_writers.remove_all_matching(
        [&](auto const&, auto const& writer) { return writer->entry_token == token; });
    m_sync_access.remove_all_matching(
        [&](auto const&, auto const& handle) { return handle->file_token == token; });
    m_snapshots.remove_all_matching(
        [&](auto const&, auto const& snapshot) { return snapshot->file_token == token; });
    m_save_targets.remove(token);
    m_entries.remove(it);
}

void FileAccessGrants::revoke_all()
{
    m_cursors.clear();
    m_writers.clear();
    m_sync_access.clear();
    m_snapshots.clear();
    m_save_targets.clear();
    m_entries.clear();
}

}
