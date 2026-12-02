/** Native storage for the pinned Code-OSS device ID on Windows. */
#pragma once

#include <string>
#include <string_view>
#include <system_error>

namespace Firefly::CodeOSS::DeviceId {

// Both operations address the current user's DeveloperTools value in the
// 64-bit registry view. Reads leave the output empty on failure.
std::error_code read_registry(std::wstring& value);

std::error_code write_registry(std::wstring_view value);

}
