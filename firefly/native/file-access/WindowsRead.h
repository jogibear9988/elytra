/** Browser-owned Windows file handles and descriptor-relative read operations. */
#pragma once

#include "Grants.h"

namespace Firefly::WindowsFileAccess {

ErrorOr<NonnullOwnPtr<Core::File>> open_absolute(StringView, FileAccessGrants::Kind);

ErrorOr<NonnullOwnPtr<Core::File>> open_child(
    Core::File const& directory, StringView name, FileAccessGrants::Kind);

ErrorOr<String> path(Core::File const&);

ErrorOr<bool> is_within(Core::File const&, StringView directory);

ErrorOr<bool> is_same_entry(Core::File const&, Core::File const&);

ErrorOr<Optional<Vector<String>>> resolve(
    Core::File const& directory, Core::File const& descendant, FileAccessGrants::Kind);

ErrorOr<FileAccessGrants::FileVersion> version(Core::File const&);

ErrorOr<ByteBuffer> read(Core::File&, u64 offset, size_t length);

class DirectoryCursor {
    AK_ALLOC_WITH_KMALLOC;

public:
    static ErrorOr<NonnullOwnPtr<DirectoryCursor>> open(Core::File const&);

    ErrorOr<Optional<FileAccessGrants::DirectoryEntry>> next();

    bool is_done() const
    {
        return m_done;
    }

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
