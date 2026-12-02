/** Use a process-private HKCU mapping to exercise the exact production registry calls. */
#include "../../compat/code-oss/device-id/WindowsRegistry.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>

namespace {
constexpr wchar_t device_key[] = L"SOFTWARE\\Microsoft\\DeveloperTools";

struct TemporaryUserRegistry {
    std::wstring name;
    HKEY root {};
    bool redirected {};

    ~TemporaryUserRegistry()
    {
        if (redirected)
            RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        if (root) {
            RegCloseKey(root);
            RegDeleteTreeW(HKEY_CURRENT_USER, name.c_str());
        }
    }

    bool install()
    {
        name = L"Software\\Elytra.DeviceIdTest-" + std::to_wstring(GetCurrentProcessId()) + L"-"
            + std::to_wstring(GetTickCount64());
        DWORD disposition {};
        auto status = RegCreateKeyExW(HKEY_CURRENT_USER, name.c_str(), 0, nullptr,
            REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, nullptr, &root, &disposition);
        if (status != ERROR_SUCCESS || disposition != REG_CREATED_NEW_KEY) {
            if (root)
                RegCloseKey(root);
            root = nullptr;
            return false;
        }

        redirected = RegOverridePredefKey(HKEY_CURRENT_USER, root) == ERROR_SUCCESS;
        return redirected;
    }
};

bool expect(bool condition, char const* message)
{
    if (!condition)
        std::fprintf(stderr, "FAIL Windows device ID: %s\n", message);
    return condition;
}
}

int main()
{
    using namespace Firefly::CodeOSS::DeviceId;

    TemporaryUserRegistry registry;
    if (!expect(registry.install(), "isolate HKCU before accessing the device ID"))
        return 1;

    std::wstring value = L"old result";
    if (!expect(read_registry(value).value() == ERROR_FILE_NOT_FOUND && value.empty(),
            "a missing ID reports its native error and clears the result"))
        return 1;

    std::wstring const expected = L"fixture-\u00e4-\U0001f680";
    if (!expect(!write_registry(expected), "persist a Unicode value")
        || !expect(!read_registry(value) && value == expected, "read the persisted value"))
        return 1;

    HKEY key {};
    if (!expect(RegOpenKeyExW(registry.root, device_key, 0,
                    KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY, &key)
                == ERROR_SUCCESS,
            "the physical value is under the private DeveloperTools key"))
        return 1;

    // The pinned addon's narrow API used to write an unterminated REG_SZ.
    // Seed that representation independently and verify our reader handles it.
    constexpr wchar_t legacy[] = L"legacy-device-id";
    auto seeded = RegSetValueExW(key, L"deviceid", 0, REG_SZ, reinterpret_cast<BYTE const*>(legacy),
        sizeof(legacy) - sizeof(wchar_t));
    bool valid = expect(seeded == ERROR_SUCCESS && !read_registry(value) && value == legacy,
        "read the original unterminated REG_SZ representation");

    valid &= expect(write_registry(std::wstring_view(L"no\0tail", 7)).value() == ERROR_INVALID_DATA
            && write_registry(std::wstring(16383, L'x')).value() == ERROR_BUFFER_OVERFLOW
            && !read_registry(value) && value == legacy,
        "invalid writes leave the existing value intact");

    DWORD wrong_type = 42;
    seeded = RegSetValueExW(key, L"deviceid", 0, REG_DWORD,
        reinterpret_cast<BYTE const*>(&wrong_type), sizeof(wrong_type));
    valid &= expect(seeded == ERROR_SUCCESS && read_registry(value) && value.empty(),
        "refuse a value of the wrong registry type");
    RegCloseKey(key);
    if (!valid)
        return 1;

    std::puts(
        "PASS Windows device ID registry, exact storage, Unicode, legacy strings and refusals");
    return 0;
}
