/** Store the device ID in the same registry location as @vscode/deviceid. */
#include "WindowsRegistry.h"

#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <array>

namespace Firefly::CodeOSS::DeviceId {

namespace {
    constexpr wchar_t key_path[] = L"SOFTWARE\\Microsoft\\DeveloperTools";
    constexpr wchar_t value_name[] = L"deviceid";
    constexpr size_t value_capacity = 16383; // Includes the REG_SZ terminator.

    std::error_code registry_error(LSTATUS status)
    {
        if (status == ERROR_SUCCESS)
            return {};
        return { status, std::system_category() };
    }
}

std::error_code read_registry(std::wstring& value)
{
    value.clear();
    std::array<wchar_t, value_capacity> buffer {};
    DWORD bytes = sizeof(buffer);
    auto status = RegGetValueW(HKEY_CURRENT_USER, key_path, value_name,
        RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buffer.data(), &bytes);
    if (status != ERROR_SUCCESS)
        return registry_error(status);

    // RegGetValueW supplies a terminator for older unterminated REG_SZ
    // values when it fits. Do not truncate data at an embedded NUL.
    if (bytes < sizeof(wchar_t) || bytes > sizeof(buffer) || bytes % sizeof(wchar_t))
        return registry_error(ERROR_INVALID_DATA);
    auto end = buffer.begin() + bytes / sizeof(wchar_t);
    auto terminator = std::find(buffer.begin(), end, L'\0');
    if (terminator != end - 1)
        return registry_error(ERROR_INVALID_DATA);
    value.assign(buffer.begin(), terminator);
    return {};
}

std::error_code write_registry(std::wstring_view value)
{
    if (value.size() >= value_capacity)
        return registry_error(ERROR_BUFFER_OVERFLOW);
    if (value.find(L'\0') != std::wstring_view::npos)
        return registry_error(ERROR_INVALID_DATA);

    // Construct the complete terminated value before opening the writable key.
    std::wstring text(value);
    HKEY key {};
    auto status = RegCreateKeyExW(HKEY_CURRENT_USER, key_path, 0, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr);
    if (status != ERROR_SUCCESS)
        return registry_error(status);

    auto bytes = static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t));
    status = RegSetValueExW(
        key, value_name, 0, REG_SZ, reinterpret_cast<BYTE const*>(text.c_str()), bytes);
    RegCloseKey(key);
    return registry_error(status);
}

}
