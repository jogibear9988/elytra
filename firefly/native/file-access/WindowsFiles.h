/** Browser-owned Windows file handles, directory-relative access, and staged writes. */
#pragma once

#include "Grants.h"

namespace Firefly::WindowsFileAccess {

ErrorOr<NonnullOwnPtr<Core::File>> open_absolute(StringView, FileAccessGrants::Kind);

ErrorOr<NonnullOwnPtr<Core::File>> open_child(
    Core::File const& directory, StringView name, FileAccessGrants::Kind, bool create = false);

ErrorOr<NonnullOwnPtr<Core::File>> duplicate(Core::File const&);

ErrorOr<void> remove_entry(Core::File const& directory, StringView name, bool recursive,
    bool check_descendant_locks, StringView protected_area, Core::File const& expected_source,
    size_t remaining_depth);

ErrorOr<NonnullOwnPtr<Core::File>> open_private_directory(
    Core::File const& directory, StringView name, bool create);

ErrorOr<NonnullOwnPtr<Core::File>> open_metadata(
    Core::File const& directory, StringView name, bool create_exclusive);

ErrorOr<void> measure_bucket(Core::File const&, size_t depth, size_t& entries, u64& bytes);

ErrorOr<void> move_entry(Core::File const& source_directory, StringView source_name,
    Core::File const& destination_directory, StringView destination_name, FileAccessGrants::Kind,
    size_t remaining_depth, Core::File const* expected_source = nullptr,
    StringView protected_area = {});

ErrorOr<void> lock_file(Core::File const&, bool exclusive);

void unlock_file(Core::File const&);

ErrorOr<void> flush(Core::File const&);

ErrorOr<NonnullOwnPtr<Core::File>> open_writable_child(
    Core::File const& directory, StringView name, bool create);

ErrorOr<NonnullOwnPtr<Core::File>> create_stage(
    Core::File const& directory, StringView name, Core::File const& original);

ErrorOr<void> discard_stage(Core::File const&);

ErrorOr<void> publish_stage(Core::File const& stage, Core::File const& directory, StringView name,
    StringView original_version);

ErrorOr<u64> size(Core::File const&);

ErrorOr<String> path(Core::File const&);

ErrorOr<bool> is_within(Core::File const&, StringView directory);

ErrorOr<bool> child_is_within(Core::File const&, StringView name, StringView directory);

ErrorOr<String> persistent_identity(Core::File const&);

ErrorOr<bool> is_same_entry(Core::File const&, Core::File const&);

ErrorOr<Optional<Vector<String>>> resolve(
    Core::File const& directory, Core::File const& descendant, FileAccessGrants::Kind);

ErrorOr<FileAccessGrants::FileVersion> version(Core::File const&);

ErrorOr<ByteBuffer> read(Core::File&, u64 offset, size_t length);

class DirectoryCursor {
    AK_ALLOC_WITH_KMALLOC;

public:
    static ErrorOr<NonnullOwnPtr<DirectoryCursor>> open(Core::File const&);

    enum class Mode { List, Remove, Measure };

    struct Entry {
        String name;
        FileAccessGrants::Kind kind;
        u64 size;
    };

    ErrorOr<Optional<Entry>> next(Mode = Mode::List);

    bool is_done() const
    {
        return m_done;
    }

    void restart();

private:
    explicit DirectoryCursor(NonnullOwnPtr<Core::File>);

    NonnullOwnPtr<Core::File> m_file;
    alignas(8) u8 m_buffer[32 * 1024] {};
    size_t m_offset { 0 };
    bool m_restart { true };
    bool m_needs_batch { true };
    bool m_done { false };
};

}
