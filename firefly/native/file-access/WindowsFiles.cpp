/** Native opens anchored to Windows directory handles. The renderer only sees saved grants. */
#include "WindowsFiles.h"
#include <AK/CharacterTypes.h>
#include <AK/HashTable.h>
#include <AK/ScopeGuard.h>
#include <AK/Utf16String.h>
#include <AK/Utf8View.h>
#include <errno.h>

#include <AK/Windows.h>
#include <aclapi.h>

namespace Firefly::WindowsFileAccess {
namespace {
    using Kind = FileAccessGrants::Kind;
    constexpr DWORD share_access = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    constexpr DWORD metadata_access = FILE_READ_ATTRIBUTES | SYNCHRONIZE;

    enum class Access {
        Read,
        Traverse,
        Create,
        Write,
        Save,
        Stage,
        Remove,
        RemoveLocked,
        Private,
        Metadata,
        CreateMetadata
    };

    Error win32_error(DWORD error)
    {
        switch (error) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_DRIVE:
            return Error::from_errno(ENOENT);
        case ERROR_DIRECTORY:
            return Error::from_errno(ENOTDIR);
        case ERROR_DIR_NOT_EMPTY:
            return Error::from_errno(ENOTEMPTY);
        case ERROR_FILE_EXISTS:
        case ERROR_ALREADY_EXISTS:
            return Error::from_errno(EEXIST);
        case ERROR_ACCESS_DENIED:
        case ERROR_SHARING_VIOLATION:
            return Error::from_errno(EACCES);
        case ERROR_WRITE_PROTECT:
            return Error::from_errno(EROFS);
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
            return Error::from_errno(ENOSPC);
        case ERROR_NOT_SUPPORTED:
        case ERROR_INVALID_FUNCTION:
            return Error::from_errno(ENOTSUP);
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
        case STATUS_OBJECT_NAME_COLLISION:
            return Error::from_errno(EEXIST);
        case STATUS_DIRECTORY_NOT_EMPTY:
            return Error::from_errno(ENOTEMPTY);
        case STATUS_MEDIA_WRITE_PROTECTED:
            return Error::from_errno(EROFS);
        case STATUS_DISK_FULL:
            return Error::from_errno(ENOSPC);
        default:
            return Error::from_errno(EIO);
        }
    }

    bool valid_name(StringView name, bool internal = false)
    {
        if (name.is_empty() || name.length() > 1020 || name.ends_with(' ') || name.ends_with('.')
            || name.starts_with(".elytra-file-"sv, CaseSensitivity::CaseInsensitive) != internal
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

    ErrorOr<NonnullOwnPtr<Core::File>> adopt(HANDLE handle, Kind kind,
        Core::File::OpenMode mode = Core::File::OpenMode::Read, bool discard_on_failure = false)
    {
        ArmedScopeGuard close = [&] {
            if (discard_on_failure) {
                FILE_DISPOSITION_INFO disposition { TRUE };
                (void)SetFileInformationByHandle(
                    handle, FileDispositionInfo, &disposition, sizeof(disposition));
            }

            CloseHandle(handle);
        };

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

        auto file = TRY(Core::File::adopt_fd(AK::to_fd(handle), mode));
        close.disarm();
        return file;
    }

    ErrorOr<NonnullOwnPtr<Core::File>> open_relative(Core::File const& directory, StringView name,
        Kind kind, Access type = Access::Read, SECURITY_DESCRIPTOR* security = nullptr)
    {
        bool metadata = type == Access::Metadata || type == Access::CreateMetadata;
        bool internal = type == Access::Stage
            || (metadata && name.is_one_of(".elytra-file-read"sv, ".elytra-file-write"sv));
        if (!valid_name(name, internal))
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
            &attributes, &component, OBJ_CASE_INSENSITIVE, AK::to_handle(directory.fd()), security);
        DWORD access = metadata_access;
        bool writable = type == Access::Write || type == Access::Save || type == Access::Stage
            || type == Access::CreateMetadata;
        if (type == Access::Remove || type == Access::RemoveLocked) {
            access |= DELETE;
            if (type == Access::RemoveLocked && kind == Kind::File)
                access |= FILE_READ_DATA;
        } else if (kind == Kind::File) {
            access |= FILE_READ_DATA;
        } else {
            access
                |= type == Access::Traverse ? FILE_TRAVERSE : FILE_LIST_DIRECTORY | FILE_TRAVERSE;
        }

        if (writable)
            access |= FILE_WRITE_DATA | READ_CONTROL;
        if (type == Access::Stage)
            access |= DELETE | WRITE_DAC;
        if (type == Access::CreateMetadata)
            access |= DELETE;
        if (type == Access::Private)
            access |= READ_CONTROL;

        auto disposition = FILE_OPEN;
        if (type == Access::Save || type == Access::Create || security)
            disposition = FILE_OPEN_IF;
        else if (type == Access::Stage || type == Access::CreateMetadata)
            disposition = FILE_CREATE;
        auto options = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT
            | (kind == Kind::Directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE);
        HANDLE handle {};
        IO_STATUS_BLOCK io_status {};
        auto status = g_system.NtCreateFile(&handle, access, &attributes, &io_status, nullptr, 0,
            share_access, disposition, options, nullptr, 0);
        if (status < 0)
            return status_error(status);
        return adopt(handle, kind,
            writable ? Core::File::OpenMode::ReadWrite : Core::File::OpenMode::Read,
            type == Access::Stage || type == Access::CreateMetadata);
    }

    ErrorOr<String> from_wide(wchar_t const* data, size_t length)
    {
        static_assert(sizeof(wchar_t) == sizeof(char16_t));
        auto view = Utf16View { reinterpret_cast<char16_t const*>(data), length };
        return Utf16String::from_utf16(view).to_utf8();
    }

    ErrorOr<ByteBuffer> token_information(HANDLE token, TOKEN_INFORMATION_CLASS type)
    {
        DWORD size = 0;
        if (GetTokenInformation(token, type, nullptr, 0, &size)
            || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            return win32_error(GetLastError());
        auto bytes = TRY(ByteBuffer::create_uninitialized(size));
        if (!GetTokenInformation(token, type, bytes.data(), size, &size))
            return win32_error(GetLastError());
        return bytes;
    }

    ErrorOr<void> check_private_acl(Core::File const& directory, PSID user, PSID default_owner)
    {
        PSID owner {};
        PACL acl {};
        PSECURITY_DESCRIPTOR descriptor {};
        auto status = GetSecurityInfo(AK::to_handle(directory.fd()), SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &acl, nullptr,
            &descriptor);
        if (status != ERROR_SUCCESS)
            return win32_error(status);
        ScopeGuard free_descriptor = [&] { LocalFree(descriptor); };

        SECURITY_DESCRIPTOR_CONTROL control {};
        DWORD revision {};
        if (!GetSecurityDescriptorControl(descriptor, &control, &revision))
            return win32_error(GetLastError());

        if (!owner || (!EqualSid(owner, user) && !EqualSid(owner, default_owner))
            || !(control & SE_DACL_PROTECTED) || !acl || acl->AceCount != 1)
            return Error::from_errno(EACCES);

        void* ace {};
        if (!GetAce(acl, 0, &ace))
            return win32_error(GetLastError());
        auto const& header = *static_cast<ACE_HEADER const*>(ace);
        if (header.AceType != ACCESS_ALLOWED_ACE_TYPE
            || header.AceFlags != (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE))
            return Error::from_errno(EACCES);

        auto& allowed = *static_cast<ACCESS_ALLOWED_ACE*>(ace);
        if (!EqualSid(&allowed.SidStart, user) || allowed.Mask != FILE_ALL_ACCESS)
            return Error::from_errno(EACCES);
        return {};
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
            current = TRY(open_relative(*current, parts[i], traversing ? Kind::Directory : kind,
                traversing ? Access::Traverse : Access::Read));
        }
    }

    return current;
}

ErrorOr<NonnullOwnPtr<Core::File>> open_child(
    Core::File const& directory, StringView name, Kind kind, bool create)
{
    return open_relative(directory, name, kind, create ? Access::Create : Access::Read);
}

ErrorOr<NonnullOwnPtr<Core::File>> open_private_directory(
    Core::File const& directory, StringView name, bool create)
{
    HANDLE token {};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return win32_error(GetLastError());
    ScopeGuard close_token = [&] { CloseHandle(token); };
    auto user = TRY(token_information(token, TokenUser));
    auto owner = TRY(token_information(token, TokenOwner));
    auto sid = reinterpret_cast<TOKEN_USER const*>(user.data())->User.Sid;
    auto default_owner = reinterpret_cast<TOKEN_OWNER const*>(owner.data())->Owner;

    SECURITY_DESCRIPTOR descriptor {};
    alignas(ACL)
        u8 acl_storage[sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE] {};
    if (create) {
        auto* acl = reinterpret_cast<ACL*>(acl_storage);
        if (!InitializeAcl(acl, sizeof(acl_storage), ACL_REVISION)
            || !AddAccessAllowedAceEx(
                acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE, FILE_ALL_ACCESS, sid)
            || !InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION)
            || !SetSecurityDescriptorDacl(&descriptor, TRUE, acl, FALSE)
            || !SetSecurityDescriptorControl(&descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
            return win32_error(GetLastError());
    }

    auto private_directory = TRY(open_relative(
        directory, name, Kind::Directory, Access::Private, create ? &descriptor : nullptr));
    TRY(check_private_acl(*private_directory, sid, default_owner));
    return private_directory;
}

ErrorOr<NonnullOwnPtr<Core::File>> open_metadata(
    Core::File const& directory, StringView name, bool create_exclusive)
{
    return open_relative(
        directory, name, Kind::File, create_exclusive ? Access::CreateMetadata : Access::Metadata);
}

ErrorOr<NonnullOwnPtr<Core::File>> duplicate(Core::File const& file)
{
    HANDLE handle {};
    auto process = GetCurrentProcess();
    if (!DuplicateHandle(
            process, AK::to_handle(file.fd()), process, &handle, 0, FALSE, DUPLICATE_SAME_ACCESS))
        return win32_error(GetLastError());
    ArmedScopeGuard close = [&] { CloseHandle(handle); };
    auto copy = TRY(Core::File::adopt_fd(AK::to_fd(handle), Core::File::OpenMode::Read));
    close.disarm();
    return copy;
}

ErrorOr<NonnullOwnPtr<Core::File>> open_writable_child(
    Core::File const& directory, StringView name, bool create)
{
    return open_relative(directory, name, Kind::File, create ? Access::Save : Access::Write);
}

static ErrorOr<void> check_replaceable_file(Core::File const& file)
{
    auto handle = AK::to_handle(file.fd());
    FILE_BASIC_INFO info {};
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &info, sizeof(info)))
        return win32_error(GetLastError());
    // Replacement must preserve encryption and named streams, including the
    // Windows security zone marker. This provider stages only the default stream.
    if (info.FileAttributes & FILE_ATTRIBUTE_ENCRYPTED)
        return Error::from_errno(ENOTSUP);

    alignas(FILE_STREAM_INFO) u8 storage[4096] {};
    if (!GetFileInformationByHandleEx(handle, FileStreamInfo, storage, sizeof(storage))) {
        auto error = GetLastError();
        if (error == ERROR_HANDLE_EOF)
            return {};
        if (error == ERROR_MORE_DATA || error == ERROR_INSUFFICIENT_BUFFER)
            return Error::from_errno(ENOTSUP);
        return win32_error(error);
    }

    auto const& stream = *reinterpret_cast<FILE_STREAM_INFO const*>(storage);
    constexpr wchar_t default_stream[] = L"::$DATA";
    constexpr auto name_bytes = sizeof(default_stream) - sizeof(wchar_t);
    if (stream.NextEntryOffset || stream.StreamNameLength != name_bytes
        || memcmp(stream.StreamName, default_stream, name_bytes))
        return Error::from_errno(ENOTSUP);
    return {};
}

static ErrorOr<void> copy_access_policy(Core::File const& source, Core::File const& target)
{
    PSID source_owner = nullptr;
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR source_security = nullptr;
    auto status = GetSecurityInfo(AK::to_handle(source.fd()), SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &source_owner, nullptr, &acl,
        nullptr, &source_security);
    if (status != ERROR_SUCCESS)
        return win32_error(status);
    ScopeGuard free_source = [&] { LocalFree(source_security); };

    auto target_handle = AK::to_handle(target.fd());
    PSID target_owner = nullptr;
    PSECURITY_DESCRIPTOR target_security = nullptr;
    status = GetSecurityInfo(target_handle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
        &target_owner, nullptr, nullptr, nullptr, &target_security);
    if (status != ERROR_SUCCESS)
        return win32_error(status);
    ScopeGuard free_target = [&] { LocalFree(target_security); };
    if (!EqualSid(source_owner, target_owner))
        return Error::from_errno(EACCES);

    SECURITY_DESCRIPTOR_CONTROL control {};
    DWORD revision {};
    if (!GetSecurityDescriptorControl(source_security, &control, &revision))
        return win32_error(GetLastError());

    auto scope = DACL_SECURITY_INFORMATION
        | (control & SE_DACL_PROTECTED ? PROTECTED_DACL_SECURITY_INFORMATION
                                       : UNPROTECTED_DACL_SECURITY_INFORMATION);
    status = SetSecurityInfo(target_handle, SE_FILE_OBJECT, scope, nullptr, nullptr, acl, nullptr);
    if (status != ERROR_SUCCESS)
        return win32_error(status);
    return {};
}

ErrorOr<NonnullOwnPtr<Core::File>> create_stage(
    Core::File const& directory, StringView name, Core::File const& original)
{
    TRY(check_replaceable_file(original));
    auto file = TRY(open_relative(directory, name, Kind::File, Access::Stage));
    ArmedScopeGuard discard = [&] { (void)discard_stage(*file); };
    TRY(copy_access_policy(original, *file));
    discard.disarm();
    return file;
}

ErrorOr<void> discard_stage(Core::File const& file)
{
    FILE_DISPOSITION_INFO disposition { TRUE };
    if (!SetFileInformationByHandle(
            AK::to_handle(file.fd()), FileDispositionInfo, &disposition, sizeof(disposition)))
        return win32_error(GetLastError());
    return {};
}

static ErrorOr<void> rename_relative(
    Core::File const& file, Core::File const& directory, StringView name, bool replace)
{
    if (!valid_name(name))
        return Error::from_errno(EINVAL);
    auto wide = TRY(to_wide_string(name));
    if (wide.size() > 256)
        return Error::from_errno(EINVAL);

    // Rename against the directory handle, with POSIX replacement semantics
    // so opened handles to the previous file stay valid.
    alignas(FILE_RENAME_INFO) u8 storage[sizeof(FILE_RENAME_INFO) + 256 * sizeof(wchar_t)] {};
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(storage);
    constexpr DWORD replace_if_exists = 0x1;
    constexpr DWORD posix_semantics = 0x2;
    rename->Flags = posix_semantics | (replace ? replace_if_exists : 0);
    rename->RootDirectory = AK::to_handle(directory.fd());
    rename->FileNameLength = static_cast<DWORD>((wide.size() - 1) * sizeof(wchar_t));
    memcpy(rename->FileName, wide.data(), wide.size() * sizeof(wchar_t));
    auto length
        = static_cast<DWORD>(offsetof(FILE_RENAME_INFO, FileName) + wide.size() * sizeof(wchar_t));
    if (!SetFileInformationByHandle(AK::to_handle(file.fd()), FileRenameInfoEx, rename, length))
        return win32_error(GetLastError());
    return {};
}

ErrorOr<void> publish_stage(Core::File const& stage, Core::File const& directory, StringView name,
    StringView original_version)
{
    auto current = TRY(open_writable_child(directory, name, false));
    if (TRY(version(*current)).fingerprint != original_version)
        return Error::from_errno(EAGAIN);
    TRY(check_replaceable_file(*current));
    TRY(copy_access_policy(*current, stage));
    TRY(flush(stage));

    auto destination = TRY(open_writable_child(directory, name, false));
    if (TRY(version(*destination)).fingerprint != original_version)
        return Error::from_errno(EAGAIN);
    return rename_relative(stage, directory, name, true);
}

static ErrorOr<void> lock_subtree(Core::File const& directory, Core::File const* target,
    size_t depth, size_t& remaining, HashTable<String>& locked_ids,
    Vector<NonnullOwnPtr<Core::File>>& locks, StringView protected_area)
{
    if (TRY(is_within(directory, protected_area)))
        return Error::from_errno(EACCES);
    if (target && TRY(is_same_entry(directory, *target)))
        return Error::from_errno(EXDEV);

    auto cursor = TRY(DirectoryCursor::open(directory));
    while (!cursor->is_done()) {
        auto next = cursor->next(DirectoryCursor::Mode::Remove);
        if (next.is_error()) {
            auto error = next.release_error();
            if (error.is_errno() && error.code() == EBUSY)
                return Error::from_errno(ENOLCK);
            return error;
        }

        auto entry = next.release_value();
        if (!entry.has_value())
            continue;
        if (!depth || !remaining)
            return Error::from_errno(E2BIG);
        --remaining;

        auto opened = TRY(open_child(directory, entry->name.bytes_as_string_view(), entry->kind));
        if (entry->kind == Kind::Directory) {
            TRY(lock_subtree(
                *opened, target, depth - 1, remaining, locked_ids, locks, protected_area));
        } else if (TRY(locked_ids.try_set(
                       TRY(persistent_identity(*opened)), AK::HashSetExistingEntryBehavior::Keep))
            == AK::HashSetResult::InsertedNewEntry) {
            TRY(lock_file(*opened, true));
            TRY(locks.try_append(move(opened)));
        }
    }

    return {};
}

ErrorOr<void> move_entry(Core::File const& source_directory, StringView source_name,
    Core::File const& destination_directory, StringView destination_name, Kind kind,
    size_t remaining_depth, Core::File const* expected_source, StringView protected_area)
{
    if (kind == Kind::Directory) {
        auto source = TRY(open_relative(source_directory, source_name, kind, Access::Remove));
        auto contents = TRY(open_child(source_directory, source_name, kind));
        if (!TRY(is_same_entry(*source, *contents))
            || (expected_source && !TRY(is_same_entry(*source, *expected_source))))
            return Error::from_errno(EAGAIN);
        size_t remaining = 4095;
        Vector<NonnullOwnPtr<Core::File>> locks;
        ScopeGuard unlock = [&] {
            for (auto const& file : locks)
                unlock_file(*file);
        };

        HashTable<String> locked_ids;
        TRY(lock_subtree(*contents, &destination_directory, remaining_depth, remaining, locked_ids,
            locks, protected_area));
        return rename_relative(*source, destination_directory, destination_name, false);
    }

    auto source
        = TRY(open_relative(source_directory, source_name, Kind::File, Access::RemoveLocked));
    if (expected_source && !TRY(is_same_entry(*source, *expected_source)))
        return Error::from_errno(EAGAIN);
    TRY(lock_file(*source, true));
    ScopeGuard unlock_source = [&] { unlock_file(*source); };

    auto destination
        = open_relative(destination_directory, destination_name, Kind::File, Access::RemoveLocked);
    if (destination.is_error()) {
        auto error = destination.release_error();
        if (error.is_errno() && error.code() == ENOENT)
            return rename_relative(*source, destination_directory, destination_name, false);
        if (error.is_errno() && error.code() == EISDIR)
            return Error::from_errno(EEXIST);
        return error;
    }

    auto target = destination.release_value();
    if (TRY(is_same_entry(*source, *target)))
        return rename_relative(*source, destination_directory, destination_name, false);

    TRY(lock_file(*target, true));
    ScopeGuard unlock_target = [&] { unlock_file(*target); };
    return rename_relative(*source, destination_directory, destination_name, true);
}

ErrorOr<void> lock_file(Core::File const& file, bool exclusive)
{
    // Put the lock near the end of the signed 64-bit offset range. Private
    // synchronous I/O is quota-bound, and staged writes use a different file.
    OVERLAPPED range {};
    range.Offset = 0xfffffff0;
    range.OffsetHigh = 0x7fffffff;
    auto flags = LOCKFILE_FAIL_IMMEDIATELY | (exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0);
    if (!LockFileEx(AK::to_handle(file.fd()), flags, 0, 1, 0, &range)) {
        auto error = GetLastError();
        return error == ERROR_LOCK_VIOLATION ? Error::from_errno(ENOLCK) : win32_error(error);
    }

    return {};
}

void unlock_file(Core::File const& file)
{
    OVERLAPPED range {};
    range.Offset = 0xfffffff0;
    range.OffsetHigh = 0x7fffffff;
    (void)UnlockFileEx(AK::to_handle(file.fd()), 0, 1, 0, &range);
}

ErrorOr<void> flush(Core::File const& file)
{
    if (!FlushFileBuffers(AK::to_handle(file.fd())))
        return win32_error(GetLastError());
    return {};
}

ErrorOr<u64> size(Core::File const& file)
{
    FILE_STANDARD_INFO info {};
    if (!GetFileInformationByHandleEx(
            AK::to_handle(file.fd()), FileStandardInfo, &info, sizeof(info)))
        return win32_error(GetLastError());
    if (info.EndOfFile.QuadPart < 0)
        return Error::from_errno(EIO);
    return static_cast<u64>(info.EndOfFile.QuadPart);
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

static ErrorOr<Optional<String>> relative_path(StringView actual, StringView directory)
{
    auto normalized = directory.replace("\\"sv, "/"sv, ReplaceMode::All);
    auto prefix = TRY(to_wide_string(normalized.view()));
    auto candidate = TRY(to_wide_string(actual));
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
    auto actual = TRY(path(file));
    return TRY(relative_path(actual.bytes_as_string_view(), directory)).has_value();
}

ErrorOr<bool> child_is_within(Core::File const& parent, StringView name, StringView directory)
{
    if (directory.is_empty())
        return false;
    if (!valid_name(name))
        return Error::from_errno(EINVAL);

    auto parent_path = TRY(path(parent));
    auto candidate = TRY(
        String::formatted("{}{}{}", parent_path, parent_path.ends_with('/') ? ""sv : "/"sv, name));
    return TRY(relative_path(candidate.bytes_as_string_view(), directory)).has_value();
}

ErrorOr<String> persistent_identity(Core::File const& file)
{
    auto id = TRY(identity(file));
    return String::formatted("{}:{:hex-dump}", id.VolumeSerialNumber,
        ReadonlyBytes { id.FileId.Identifier, sizeof(id.FileId.Identifier) });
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
    auto descendant_path = TRY(path(descendant));
    auto relative = TRY(relative_path(
        descendant_path.bytes_as_string_view(), directory_path.bytes_as_string_view()));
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

    if (standard.EndOfFile.QuadPart < 0)
        return Error::from_errno(EIO);
    auto fingerprint = TRY(String::formatted("{}:{:hex-dump}:{}:{}:{}", id.VolumeSerialNumber,
        ReadonlyBytes { id.FileId.Identifier, sizeof(id.FileId.Identifier) },
        standard.EndOfFile.QuadPart, basic.LastWriteTime.QuadPart, basic.ChangeTime.QuadPart));
    constexpr i64 windows_epoch_to_unix_ms = 11'644'473'600'000;
    auto modified = basic.LastWriteTime.QuadPart / 10'000 - windows_epoch_to_unix_ms;
    return FileAccessGrants::FileVersion { move(fingerprint), modified,
        static_cast<u64>(standard.EndOfFile.QuadPart) };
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

void DirectoryCursor::restart()
{
    m_done = false;
    m_restart = true;
    m_needs_batch = true;
}

ErrorOr<Optional<DirectoryCursor::Entry>> DirectoryCursor::next(Mode mode)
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
                return Optional<Entry> {};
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

        if (entry.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            if (mode != Mode::List)
                return Error::from_errno(EACCES);
            return Optional<Entry> {};
        }

        auto name = TRY(from_wide(entry.FileName, entry.FileNameLength / sizeof(wchar_t)));
        auto component = name.bytes_as_string_view();
        if (component.is_one_of("."sv, ".."sv))
            return Optional<Entry> {};
        bool staged = component.starts_with(".elytra-file-"sv, CaseSensitivity::CaseInsensitive);
        if (mode == Mode::Measure && staged && (entry.FileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            return Error::from_errno(EACCES);
        if (!valid_name(component, mode == Mode::Measure && staged)) {
            if (mode != Mode::List) {
                if (staged)
                    return Error::from_errno(EBUSY);
                return Error::from_errno(EACCES);
            }

            return Optional<Entry> {};
        }

        auto kind = entry.FileAttributes & FILE_ATTRIBUTE_DIRECTORY ? Kind::Directory : Kind::File;
        if (entry.EndOfFile.QuadPart < 0)
            return Error::from_errno(EIO);
        return Optional<Entry> { { move(name), kind, static_cast<u64>(entry.EndOfFile.QuadPart) } };
    }

    return Optional<Entry> {};
}

ErrorOr<void> measure_bucket(Core::File const& directory, size_t depth, size_t& entries, u64& bytes)
{
    if (!depth)
        return Error::from_errno(E2BIG);
    auto cursor = TRY(DirectoryCursor::open(directory));
    while (!cursor->is_done()) {
        auto entry = TRY(cursor->next(DirectoryCursor::Mode::Measure));
        if (!entry.has_value())
            continue;
        if (!entries)
            return Error::from_errno(E2BIG);
        --entries;

        if (entry->kind == Kind::Directory) {
            auto child
                = TRY(open_child(directory, entry->name.bytes_as_string_view(), Kind::Directory));
            TRY(measure_bucket(*child, depth - 1, entries, bytes));
        } else {
            if (entry->size > bytes)
                return Error::from_errno(ENOSPC);
            bytes -= entry->size;
        }
    }

    return {};
}

static ErrorOr<void> remove_tree(Core::File const& entry, Kind kind, bool recursive,
    StringView protected_area, size_t remaining_depth, size_t& remaining_entries,
    size_t& remaining_scans)
{
    if (remaining_depth == 0 || remaining_entries == 0)
        return Error::from_errno(E2BIG);
    --remaining_entries;
    if (TRY(is_within(entry, protected_area)))
        return Error::from_errno(EACCES);

    if (kind == Kind::Directory && recursive) {
        auto cursor = TRY(DirectoryCursor::open(entry));
        // Restart after each deletion. Enumeration cookies can skip siblings on
        // some filesystems when entries are deleted under a live cursor.
        while (!cursor->is_done()) {
            if (remaining_scans == 0)
                return Error::from_errno(E2BIG);
            --remaining_scans;
            auto child = TRY(cursor->next(DirectoryCursor::Mode::Remove));
            if (!child.has_value())
                continue;
            auto child_handle = open_relative(
                entry, child->name.bytes_as_string_view(), child->kind, Access::Remove);
            if (child_handle.is_error()) {
                if (child_handle.error().is_errno() && child_handle.error().code() == ENOENT)
                    continue;
                return child_handle.release_error();
            }

            TRY(remove_tree(*child_handle.value(), child->kind, true, protected_area,
                remaining_depth - 1, remaining_entries, remaining_scans));
            cursor->restart();
        }

        if (TRY(is_within(entry, protected_area)))
            return Error::from_errno(EACCES);
    }

    constexpr DWORD remove_name = 0x1;
    constexpr DWORD posix_semantics = 0x2;
    FILE_DISPOSITION_INFO_EX disposition { remove_name | posix_semantics };
    if (!SetFileInformationByHandle(
            AK::to_handle(entry.fd()), FileDispositionInfoEx, &disposition, sizeof(disposition)))
        return win32_error(GetLastError());
    return {};
}

ErrorOr<void> remove_entry(Core::File const& directory, StringView name, bool recursive,
    bool check_descendant_locks, StringView protected_area, Core::File const& expected_source,
    size_t remaining_depth)
{
    if (TRY(is_within(directory, protected_area)))
        return Error::from_errno(EACCES);

    auto kind = Kind::File;
    auto entry = open_relative(directory, name, kind, Access::RemoveLocked);
    if (entry.is_error() && entry.error().is_errno() && entry.error().code() == EISDIR) {
        kind = Kind::Directory;
        entry = open_relative(directory, name, kind, Access::RemoveLocked);
    }

    if (entry.is_error())
        return entry.release_error();
    if (!TRY(is_same_entry(*entry.value(), expected_source)))
        return Error::from_errno(ENOENT);

    Vector<NonnullOwnPtr<Core::File>> locks;
    bool held_file = false;
    ScopeGuard unlock = [&] {
        if (held_file)
            unlock_file(*entry.value());
        for (auto const& file : locks)
            unlock_file(*file);
    };

    if (kind == Kind::Directory && (recursive || check_descendant_locks)) {
        size_t remaining = 4095;
        HashTable<String> locked_ids;
        auto preflight = lock_subtree(*entry.value(), nullptr, remaining_depth - 1, remaining,
            locked_ids, locks, protected_area);
        if (!recursive && preflight.is_error() && preflight.error().is_errno()
            && preflight.error().code() == E2BIG)
            return Error::from_errno(ENOTEMPTY);
        TRY(move(preflight));
    } else if (kind == Kind::File) {
        TRY(lock_file(*entry.value(), true));
        held_file = true;
    }

    size_t remaining_entries = 4096;
    size_t remaining_scans = 20 * 1024;
    return remove_tree(*entry.value(), kind, recursive, protected_area, remaining_depth,
        remaining_entries, remaining_scans);
}

}
