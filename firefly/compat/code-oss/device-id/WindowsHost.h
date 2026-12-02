/** Register the registry binding in an opted-in Windows main-process realm. */
#pragma once

#include <LibJS/Runtime/Completion.h>

namespace JS {
class Realm;
}

namespace Mite {
class ModuleLoader;
}

namespace Firefly::CodeOSS::DeviceId {

JS::ThrowCompletionOr<void> install_windows_host(Mite::ModuleLoader&, JS::Realm&);

}
