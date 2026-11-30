/** Native opens anchored to Windows directory handles. The renderer only sees saved grants. */
#include "WindowsRead.h"
#include <AK/CharacterTypes.h>
#include <AK/ScopeGuard.h>
#include <AK/Utf16String.h>
#include <AK/Utf8View.h>
#include <errno.h>

#include <AK/Windows.h>

namespace Firefly::WindowsFileAccess {
namespace {
    using Kind = FileAccessGrants::Kind;
    constexpr DWORD share_access = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    constexpr DWORD metadata_access = FILE_READ_ATTRIBUTES | SYNCHRONIZE;

    Error win32_error(DWORD error)
    {
        switch (error) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_DRIVE:
            return Error::from_errno(ENOENT);
        case ERROR_DIRECTORY:
            return Error::from_errno(ENOTDIR);
        case ERROR_ACCESS_DENIED:
        case ERROR_SHARING_VIOLATION:
            return Error::from_errno(EACCES);
        case ERROR_INVALID_NAME:
        case ERROR_FILENAME_EXCED_RANGE:
            return Error::from_errno(EINVAL);
        default:
            return Error::from_windows_error(error);
        }
    }

    Error status_error(NTSTATUS status)
    {
        switch (status) {
        case STATUS_OBJECT_NAME_NOT_FOUND:
        case STATUS_OBJECT_PATH_NOT_FOUND:
        case STATUS_NO_SUCH_FILE:
        case STATUS_DELETE_PENDING:
            return Error::from_errno(ENOENT);
        case STATUS_NOT_A_DIRECTORY:
            return Error::from_errno(ENOTDIR);
        case STATUS_FILE_IS_A_DIRECTORY:
            return Error::from_errno(EISDIR);
        case STATUS_ACCESS_DENIED:
        case STATUS_SHARING_VIOLATION:
            return Error::from_errno(EACCES);
        case STATUS_OBJECT_NAME_INVALID:
            return Error::from_errno(EINVAL);
        default:
            return Error::from_errno(EIO);
        }
    }

    bool valid_name(StringView name)
    {
        if (name.is_empty() || name.length() > 1020 || name.ends_with(' ') || name.ends_with('.')
            || name.starts_with(".elytra-file-"sv, CaseSensitivity::CaseInsensitive)
            || !Utf8View { name }.validate())
            return false;

        for (auto ch : name) {
            if (static_cast<u8>(ch) < ' ' || (R"(/\:*?"<>|)"sv).contains(ch))
                return false;
        }

        return true;
    }

    bool is_drive_path(StringView bytes)
    {
        return bytes.length() >= 3 && is_ascii_alpha(bytes[0]) && bytes[1] == ':'
            && bytes[2] == '/';
    }

    ErrorOr<NonnullOwnPtr<Core::File>> adopt(HANDLE handle, Kind kind)
    {
        ArmedScopeGuard close = [&] { CloseHandle(handle); };
        if (GetFileType(handle) != FILE_TYPE_DISK)
            return Error::from_errno(EACCES);

        FILE_ATTRIBUTE_TAG_INFO attributes {};
        if (!GetFileInformationByHandleEx(
                handle, FileAttributeTagInfo, &attributes, sizeof(attributes)))
            return win32_error(GetLastError());
        if (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            return Error::from_errno(EACCES);
        bool directory = attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        if (directory != (kind == Kind::Directory))
            return Error::from_errno(directory ? EISDIR : ENOTDIR);

        auto file = TRY(Core::File::adopt_fd(AK::to_fd(handle), Core::File::OpenMode::Read));
        close.disarm();
        return file;
    }

    ErrorOr<NonnullOwnPtr<Core::File>> open_relative(
        Core::File const& directory, StringView name, Kind kind, bool traversing)
    {
        if (!valid_name(name))
            return Error::from_errno(EINVAL);
        auto wide = TRY(to_wide_string(name));
        auto units = wide.size() - 1;
        if (units > 255)
            return Error::from_errno(EINVAL);
        auto bytes = static_cast<USHORT>(units * sizeof(wchar_t));
        UNICODE_STRING component { bytes, bytes, wide.data() };

        // Resolve exactly one component against a held directory object. A
        // reparse point is opened for inspection and refused before any read.
        OBJECT_ATTRIBUTES attributes {};
        InitializeObjectAttributes(
            &attributes, &component, OBJ_CASE_INSENSITIVE, AK::to_handle(directory.fd()), nullptr);
        DWORD access = metadata_access;
        if (kind == Kind::File)
            access |= FILE_READ_DATA;
        else
            access |= traversing ? FILE_TRAVERSE : FILE_LIST_DIRECTORY | FILE_TRAVERSE;
        auto options = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT
            | (kind == Kind::Directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE);
        HANDLE handle {};
        IO_STATUS_BLOCK io_status {};
        auto status = g_system.NtCreateFile(&handle, access, &attributes, &io_status, nullptr, 0,
            share_access, FILE_OPEN, options, nullptr, 0);
        if (status < 0)
            return status_error(status);
        return adopt(handle, kind);
    }

    ErrorOr<String> from_wide(wchar_t const* data, size_t length)
    {
        static_assert(sizeof(wchar_t) == sizeof(char16_t));
        auto view = Utf16View { reinterpret_cast<char16_t const*>(data), length };
        return Utf16String::from_utf16(view).to_utf8();
    }

    ErrorOr<FILE_ID_INFO> identity(Core::File const& file)
    {
        FILE_ID_INFO info {};
        if (!GetFileInformationByHandleEx(
                AK::to_handle(file.fd()), FileIdInfo, &info, sizeof(info)))
            return win32_error(GetLastError());
        return info;
    }
}

ErrorOr<NonnullOwnPtr<Core::File>> open_absolute(StringView path, Kind kind)
{
    if (path.length() > 4096 || path.contains('\0') || !Utf8View { path }.validate())
        return Error::from_errno(EINVAL);

    auto normalized = path.replace("\\"sv, "/"sv, ReplaceMode::All);
    auto bytes = normalized.view();
    if (!is_drive_path(bytes))
        return Error::from_errno(EINVAL);

    auto drive = TRY(to_wide_string(bytes.substring_view(0, 3)));
    drive[2] = L'\\';
    auto type = GetDriveTypeW(drive.data());
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_CDROM
        && type != DRIVE_RAMDISK)
        return Error::from_errno(EACCES);

    auto tail = bytes.substring_view(3);
    if (tail.ends_with('/'))
        tail = tail.substring_view(0, tail.length() - 1);
    auto parts = tail.split_view('/', SplitBehavior::KeepEmpty);
    auto at_root = tail.is_empty();
    if (at_root && kind != Kind::Directory)
        return Error::from_errno(EISDIR);

    auto handle = CreateFileW(drive.data(),
        metadata_access | FILE_TRAVERSE | (at_root ? FILE_LIST_DIRECTORY : 0), share_access,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return win32_error(GetLastError());
    auto current = TRY(adopt(handle, Kind::Directory));

    if (!at_root) {
        for (size_t i = 0; i < parts.size(); ++i) {
            auto traversing = i + 1 < parts.size();
            current = TRY(
                open_relative(*current, parts[i], traversing ? Kind::Directory : kind, traversing));
        }
    }

    return current;
}

ErrorOr<NonnullOwnPtr<Core::File>> open_child(
    Core::File const& directory, StringView name, Kind kind)
{
    return open_relative(directory, name, kind, false);
}

ErrorOr<String> path(Core::File const& file)
{
    Vector<wchar_t> buffer;
    auto handle = AK::to_handle(file.fd());
    auto capacity
        = GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!capacity)
        return win32_error(GetLastError());
    if (capacity > 32768)
        return Error::from_errno(E2BIG);
    TRY(buffer.try_resize(capacity));
    auto size = GetFinalPathNameByHandleW(
        handle, buffer.data(), capacity, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!size)
        return win32_error(GetLastError());
    if (size >= capacity)
        return Error::from_errno(EAGAIN);
    if (size < 7 || buffer[0] != L'\\' || buffer[1] != L'\\' || buffer[2] != L'?'
        || buffer[3] != L'\\')
        return Error::from_errno(EACCES);
    auto normalized
        = TRY(TRY(from_wide(buffer.data() + 4, size - 4)).replace("\\"sv, "/"sv, ReplaceMode::All));
    if (!is_drive_path(normalized.bytes_as_string_view()))
        return Error::from_errno(EACCES);
    return normalized;
}

static ErrorOr<Optional<String>> relative_path(Core::File const& file, StringView directory)
{
    auto normalized = directory.replace("\\"sv, "/"sv, ReplaceMode::All);
    auto actual = TRY(path(file));
    auto prefix = TRY(to_wide_string(normalized.view()));
    auto candidate = TRY(to_wide_string(actual.bytes_as_string_view()));
    auto length = prefix.size() - 1;
    if (!length || candidate.size() < prefix.size()
        || CompareStringOrdinal(candidate.data(), static_cast<int>(length), prefix.data(),
               static_cast<int>(length), TRUE)
            != CSTR_EQUAL)
        return Optional<String> {};

    if (candidate.size() == prefix.size())
        return Optional<String> { String {} };
    if (prefix[length - 1] != L'/') {
        if (candidate[length] != L'/')
            return Optional<String> {};
        ++length;
    }

    return Optional<String> { TRY(
        from_wide(candidate.data() + length, candidate.size() - 1 - length)) };
}

ErrorOr<bool> is_within(Core::File const& file, StringView directory)
{
    if (directory.is_empty())
        return false;
    return TRY(relative_path(file, directory)).has_value();
}

ErrorOr<bool> is_same_entry(Core::File const& first, Core::File const& second)
{
    auto a = TRY(identity(first));
    auto b = TRY(identity(second));
    return a.VolumeSerialNumber == b.VolumeSerialNumber
        && ReadonlyBytes { a.FileId.Identifier, sizeof(a.FileId.Identifier) }
        == ReadonlyBytes { b.FileId.Identifier, sizeof(b.FileId.Identifier) };
}

ErrorOr<Optional<Vector<String>>> resolve(
    Core::File const& directory, Core::File const& descendant, Kind kind)
{
    if (kind == Kind::Directory && TRY(is_same_entry(directory, descendant)))
        return Optional<Vector<String>> { Vector<String> {} };

    auto directory_path = TRY(path(directory));
    auto relative = TRY(relative_path(descendant, directory_path.bytes_as_string_view()));
    if (!relative.has_value() || relative->is_empty())
        return Optional<Vector<String>> {};

    auto parts = relative->bytes_as_string_view().split_view('/', SplitBehavior::KeepEmpty);
    if (parts.size() > 64)
        return Optional<Vector<String>> {};

    // A path is a hint. Walk from the held grant and verify the final file ID.
    Vector<String> components;
    OwnPtr<Core::File> parent;
    for (size_t index = 0; index < parts.size(); ++index) {
        auto opened = open_child(parent ? *parent : directory, parts[index],
            index + 1 == parts.size() ? kind : Kind::Directory);
        if (opened.is_error())
            return Optional<Vector<String>> {};
        parent = opened.release_value();
        TRY(components.try_append(TRY(String::from_utf8(parts[index]))));
    }

    if (!parent || !TRY(is_same_entry(*parent, descendant)))
        return Optional<Vector<String>> {};
    return Optional<Vector<String>> { move(components) };
}

ErrorOr<FileAccessGrants::FileVersion> version(Core::File const& file)
{
    auto id = TRY(identity(file));
    FILE_BASIC_INFO basic {};
    FILE_STANDARD_INFO standard {};
    auto handle = AK::to_handle(file.fd());
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic))
        || !GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard)))
        return win32_error(GetLastError());

    auto fingerprint = TRY(String::formatted("{}:{:hex-dump}:{}:{}:{}", id.VolumeSerialNumber,
        ReadonlyBytes { id.FileId.Identifier, sizeof(id.FileId.Identifier) },
        standard.EndOfFile.QuadPart, basic.LastWriteTime.QuadPart, basic.ChangeTime.QuadPart));
    constexpr i64 windows_epoch_to_unix_ms = 11'644'473'600'000;
    auto modified = basic.LastWriteTime.QuadPart / 10'000 - windows_epoch_to_unix_ms;
    return FileAccessGrants::FileVersion { move(fingerprint), modified };
}

ErrorOr<ByteBuffer> read(Core::File& file, u64 offset, size_t length)
{
    auto data = TRY(ByteBuffer::create_uninitialized(length));
    TRY(file.seek(static_cast<i64>(offset), SeekMode::SetPosition));
    size_t used = 0;
    while (used < length) {
        auto block = TRY(file.read_some(data.bytes().slice(used)));
        if (block.is_empty())
            break;
        used += block.size();
    }

    data.resize(used);
    return data;
}

DirectoryCursor::DirectoryCursor(NonnullOwnPtr<Core::File> file)
    : m_file(move(file))
{
}

ErrorOr<NonnullOwnPtr<DirectoryCursor>> DirectoryCursor::open(Core::File const& directory)
{
    auto handle = ReOpenFile(AK::to_handle(directory.fd()), FILE_LIST_DIRECTORY | metadata_access,
        share_access, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
    if (handle == INVALID_HANDLE_VALUE)
        return win32_error(GetLastError());
    auto file = TRY(adopt(handle, Kind::Directory));
    return adopt_nonnull_own_or_enomem(new (nothrow) DirectoryCursor(move(file)));
}

ErrorOr<Optional<FileAccessGrants::DirectoryEntry>> DirectoryCursor::next()
{
    if (!m_done) {
        if (m_needs_batch) {
            auto information = m_restart ? FileFullDirectoryRestartInfo : FileFullDirectoryInfo;
            if (!GetFileInformationByHandleEx(
                    AK::to_handle(m_file->fd()), information, m_buffer, sizeof(m_buffer))) {
                auto error = GetLastError();
                if (error != ERROR_NO_MORE_FILES)
                    return win32_error(error);
                m_done = true;
                return Optional<FileAccessGrants::DirectoryEntry> {};
            }

            m_restart = false;
            m_needs_batch = false;
            m_offset = 0;
        }

        auto remaining = sizeof(m_buffer) - m_offset;
        constexpr auto name_offset = offsetof(FILE_FULL_DIR_INFO, FileName);
        if (remaining < name_offset)
            return Error::from_errno(EIO);
        auto const& entry = *reinterpret_cast<FILE_FULL_DIR_INFO const*>(m_buffer + m_offset);
        if ((entry.FileNameLength % sizeof(wchar_t))
            || entry.FileNameLength > remaining - name_offset)
            return Error::from_errno(EIO);

        if (entry.NextEntryOffset == 0) {
            m_needs_batch = true;
        } else {
            if (entry.NextEntryOffset < name_offset + entry.FileNameLength
                || entry.NextEntryOffset > remaining
                || entry.NextEntryOffset % alignof(FILE_FULL_DIR_INFO))
                return Error::from_errno(EIO);
            m_offset += entry.NextEntryOffset;
        }

        if (entry.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            return Optional<FileAccessGrants::DirectoryEntry> {};
        auto name = TRY(from_wide(entry.FileName, entry.FileNameLength / sizeof(wchar_t)));
        if (!valid_name(name.bytes_as_string_view()))
            return Optional<FileAccessGrants::DirectoryEntry> {};
        auto kind = entry.FileAttributes & FILE_ATTRIBUTE_DIRECTORY ? Kind::Directory : Kind::File;
        return Optional<FileAccessGrants::DirectoryEntry> { { move(name), kind } };
    }

    return Optional<FileAccessGrants::DirectoryEntry> {};
}

}
