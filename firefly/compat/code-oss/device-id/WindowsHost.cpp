/** Map the original package's two native functions onto the Windows registry. */
#include "WindowsHost.h"
#include "WindowsRegistry.h"
#include "modules/ModuleLoader.h"

#include <LibGC/Root.h>
#include <LibJS/Runtime/Error.h>
#include <LibJS/Runtime/NativeFunction.h>
#include <LibJS/Runtime/PrimitiveString.h>

namespace Firefly::CodeOSS::DeviceId {

JS::ThrowCompletionOr<void> install_windows_host(Mite::ModuleLoader& modules, JS::Realm& realm)
{
    GC::Root exports { JS::Object::create(realm, nullptr) };
    exports->define_native_function(
        realm, "GetDeviceId"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            std::wstring value;
            if (read_registry(value))
                return vm.throw_completion<JS::Error>("Unable to open registry key"_utf16);

            std::u16string utf16(value.begin(), value.end());
            auto text = Utf16String::from_utf16(Utf16View { utf16.data(), utf16.size() });
            return JS::PrimitiveString::create(vm, move(text));
        },
        0, JS::default_attributes);
    exports->define_native_function(
        realm, "SetDeviceId"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto argument = vm.argument(0);
            if (!argument.is_string())
                return vm.throw_completion<JS::TypeError>("Device ID must be a string"_utf16);
            auto text = argument.as_string().utf16_string_view();
            if (text.length_in_code_units() >= 16383)
                return vm.throw_completion<JS::Error>("String too long"_utf16);
            auto utf8 = text.to_byte_string();
            if (utf8.is_error())
                return vm.throw_completion<JS::TypeError>("Device ID must be valid UTF-16"_utf16);
            if (utf8.value().length() >= 16383)
                return vm.throw_completion<JS::Error>("String too long"_utf16);

            std::wstring value;
            value.reserve(text.length_in_code_units());
            for (size_t index = 0; index < text.length_in_code_units(); ++index)
                value.push_back(static_cast<wchar_t>(text.code_unit_at(index)));

            if (write_registry(value))
                return vm.throw_completion<JS::Error>("Unable to set registry value"_utf16);
            return JS::js_undefined();
        },
        1, JS::default_attributes);
    return modules.register_host_module(
        "firefly-device-id-registry", *exports, { "GetDeviceId", "SetDeviceId" });
}

}
