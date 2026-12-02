/** Redirect HKCU to a temporary subtree for an isolated test process. */
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <string>
#include <windows.h>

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
