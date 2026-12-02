/** Exercise the production host in Mite with the real deviceid package. */
#include "../../compat/code-oss/device-id/WindowsHost.h"
#include "../../compat/code-oss/device-id/WindowsRegistry.h"
#include "TemporaryUserRegistry.h"
#include "core/Runtime.h"
#include "platform/process/WindowsArguments.h"
#include <cstdio>

int wmain(int argc, wchar_t** wide_argv)
{
    TemporaryUserRegistry registry;
    if (!registry.install()) {
        std::fputs("Cannot isolate HKCU for the Code-OSS device ID fixture\n", stderr);
        return 1;
    }

    Mite::WindowsArguments arguments;
    if (!arguments.initialize(argc, wide_argv))
        return 1;

    Mite::HostHooks hooks;
    hooks.initialize
        = [](JS::VM&, JS::Realm& realm, Mite::ModuleLoader& modules, Mite::EventLoop&) {
              return Firefly::CodeOSS::DeviceId::install_windows_host(modules, realm);
          };

    auto status = Mite::run(argc, arguments.data(), hooks);
    if (status)
        return status;

    std::wstring value;
    if (Firefly::CodeOSS::DeviceId::read_registry(value)
        || value != L"registry-\u00e4-\U0001f680") {
        std::fputs(
            "The original JavaScript package did not persist the expected native value\n", stderr);
        return 1;
    }

    std::puts("PASS independent Windows registry readback after original Code-OSS package");
    return 0;
}
