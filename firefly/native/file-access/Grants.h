/** Own native file capabilities for one browser view. */
#pragma once

#include <AK/ByteBuffer.h>
#include <AK/HashMap.h>
#include <AK/RefPtr.h>
#include <AK/String.h>
#include <AK/Vector.h>
#include <LibCore/File.h>
#include <LibWebCommon/HTML/CrossProcessId.h>

namespace Firefly {

class FileAccessGrants {
public:
    enum class Kind : u8 { File, Directory };
    enum class WriterLock : u8 { Shared, Exclusive, Siloed };

    struct NativeReference {
        String ticket;
        Vector<String> components;
    };

    struct Handle {
        String token;
        String name;
        Kind kind;
        Optional<Vector<String>> private_path;
        Optional<NativeReference> native_reference;
    };

    struct DirectoryEntry {
        String name;
        Kind kind;
    };

    struct DirectoryPage {
        Vector<DirectoryEntry> entries;
        bool done { false };
    };

    using Document = Web::HTML::CrossProcessId;
    static constexpr size_t max_grants = 256;
    static constexpr size_t max_entries_per_page = 64;
    static constexpr size_t max_read_size = 1024 * 1024;

    FileAccessGrants();

    ~FileAccessGrants();

    static bool supported();

    // Only native picker completions supply paths. Subsequent requests operate
    // on opaque tokens and single child names relative to an opened directory.
    ErrorOr<Handle> admit(Document, StringView absolute_path, Kind, bool writable = false);

    ErrorOr<Handle> admit_save(Document, StringView absolute_path);

    ErrorOr<Handle> duplicate_read_grant(Document, String const& token);

    static ErrorOr<void> ensure_private_area(StringView profile_data);

    static ErrorOr<u64> private_usage(StringView profile_data, StringView bucket_key);

    ErrorOr<Handle> admit_private(Document, StringView profile_data, StringView bucket_key);

    ErrorOr<Handle> reopen_private(Document, StringView profile_data, StringView bucket_key,
        Vector<String> const& components, Kind);

    ErrorOr<void> issue_native_reference(
        Document, Handle&, StringView profile_data, StringView origin_key);

    ErrorOr<Handle> reopen_native(
        Document, StringView profile_data, StringView origin_key, NativeReference const&, Kind);

    void set_private_area(String directory)
    {
        m_private_area = move(directory);
    }

    ErrorOr<String> begin_write(
        Document, String const& token, bool keep_existing_data, WriterLock = WriterLock::Shared);

    ErrorOr<String> start_write(Document, String const& token, bool keep_existing_data, WriterLock);

    ErrorOr<bool> prepare_write(Document, String const& writer);

    ErrorOr<void> write(Document, String const& writer, u64 offset, ReadonlyBytes);

    ErrorOr<void> truncate(Document, String const& writer, u64 size);

    ErrorOr<void> finish_write(Document, String const& writer, bool commit);

    ErrorOr<String> begin_sync(Document, String const& file, bool writable, bool exclusive);

    ErrorOr<ByteBuffer> sync_read(Document, String const&, u64 offset, size_t count);

    ErrorOr<size_t> sync_write(
        Document, String const&, u64 offset, ReadonlyBytes, Optional<u64> write_end = {});

    ErrorOr<void> sync_truncate(Document, String const&, u64 size);

    ErrorOr<u64> sync_size(Document, String const&);

    ErrorOr<void> sync_flush(Document, String const&);

    void close_sync(Document, String const&);

    ErrorOr<Handle> child(
        Document, String const& token, StringView name, Kind, bool create = false);

    ErrorOr<void> remove(Document, String const& directory, StringView name, bool recursive);

    ErrorOr<void> remove_private_entry(Document, String const& token, bool recursive);

    ErrorOr<void> remove_native_entry(Document, String const& token, bool recursive);

    ErrorOr<Handle> move_private_entry(Document, String const& token,
        Optional<String> const& directory, Optional<String> const& name);

    ErrorOr<Handle> move_native_entry(Document, String const& token,
        Optional<String> const& directory, Optional<String> const& name);

    ErrorOr<bool> is_same_entry(Document, String const&, String const&) const;

    ErrorOr<Optional<Vector<String>>> resolve(
        Document, String const& directory, String const& descendant) const;

    ErrorOr<StringView> permission(Document, String const& token, bool writable) const;

    ErrorOr<String> name(Document, String const& token) const;

    ErrorOr<String> directory_hint(Document, String const& token) const;

    bool has_native_reference(Document, String const& token) const;

    ErrorOr<void> remember_permission(Document, String const& token, StringView profile_data,
        StringView origin_key, bool writable);

    ErrorOr<void> set_read_permission(Document, String const& token, bool granted);

    ErrorOr<void> set_write_permission(Document, String const& token, bool granted);

    struct FileVersion {
        String fingerprint;
        i64 last_modified;
        u64 size;
    };

    struct SnapshotHandle {
        String token;
        FileVersion version;
        String name;
        bool cloned { false };
    };

    enum class SnapshotMode { PreferClone, Copy };
    ErrorOr<SnapshotHandle> begin_snapshot(Document, String const& file, StringView profile_data,
        SnapshotMode = SnapshotMode::PreferClone);

    // Empty while copying. A completed snapshot exposes only the read descriptor.
    ErrorOr<OwnPtr<Core::File>> prepare_snapshot(Document, String const& snapshot);

    void close_snapshot(Document, String const& snapshot);

    ErrorOr<FileVersion> file_version(Document, String const& token) const;

    ErrorOr<ByteBuffer> read(Document, String const& token, u64 offset, size_t count) const;

    ErrorOr<String> begin_iteration(Document, String const& directory_token);

    ErrorOr<DirectoryPage> next_entries(Document, String const& cursor_token, size_t count);

    void close_iteration(Document, String const& cursor_token);

    // OPFS requests consume the descriptor grant. An active writer,
    // access handle, snapshot or cursor can continue to use its backing entry.
    bool consume_private_grant(Document, String const& token);

    void collect_consumed_private_grants();

    void release(Document, String const& token);

    void revoke_all();

private:
    struct PrivateBucket;
    struct EntryFile;

    struct Entry {
        Document owner;
        Kind kind;
        NonnullRefPtr<EntryFile> file;
        Core::File& descriptor() const;

        bool writable;
        bool write_denied { false };
        String name;
        RefPtr<PrivateBucket> private_bucket;
        Optional<Vector<String>> private_path;
        Optional<NativeReference> native_reference;
        bool readable { true };
        bool read_denied { false };
        bool private_grant_consumed { false };
    };

    struct Cursor;
    struct SaveTarget;
    struct WriteSequence;
    struct Writer;
    struct SyncAccess;
    struct ReadSnapshot;
    static constexpr size_t max_cursors = 32;
    static constexpr size_t max_scans_per_page = 256;

    ErrorOr<Handle> remember(Document, StringView name, Kind, NonnullOwnPtr<Core::File>,
        bool writable = false, RefPtr<PrivateBucket> = {}, Optional<Vector<String>> = {});

    ErrorOr<Handle> admit_saved_file(Document, StringView name, NonnullOwnPtr<Core::File> parent,
        bool create, RefPtr<PrivateBucket> = {}, Optional<Vector<String>> = {});

    ErrorOr<Handle> remember_saved_file(Document, StringView name, NonnullOwnPtr<Core::File> file,
        NonnullOwnPtr<SaveTarget>, RefPtr<PrivateBucket>, Optional<Vector<String>>);

    ErrorOr<Entry const*> lookup(Document, String const& token, bool require_read = true) const;

    ErrorOr<Writer*> lookup_writer(Document, String const& token);

    ErrorOr<SyncAccess*> lookup_sync(Document, String const& token, bool writable = false);

    ErrorOr<Entry const*> lookup(Document, String const& token, Kind) const;

    String new_token() const;

    static ErrorOr<void> move_file(Core::File const& source_parent, ByteString const& source_name,
        Core::File const& destination, ByteString const& name,
        Core::File const* expected_source = nullptr);

    ErrorOr<void> remove_child(Core::File const& directory, StringView name, bool recursive,
        bool private_entry, Core::File const* expected_source = nullptr) const;

    ErrorOr<void> check_public_directory(int fd) const;

    bool in_private_area(StringView path) const;

    String m_private_area;

    HashMap<String, Entry> m_entries;
    HashMap<String, NonnullOwnPtr<SaveTarget>> m_save_targets;
    HashMap<String, NonnullOwnPtr<Writer>> m_writers;
    HashMap<String, NonnullOwnPtr<SyncAccess>> m_sync_access;
    HashMap<String, NonnullOwnPtr<Cursor>> m_cursors;
    HashMap<String, NonnullOwnPtr<ReadSnapshot>> m_snapshots;
};

}
