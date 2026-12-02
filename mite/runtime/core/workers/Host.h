/** Independent worker VM threads communicate only through bounded owned bytes. */
#pragma once
#include <LibJS/Runtime/Realm.h>
#include <string>
#include <vector>

namespace Mite {
class EventLoop;
GC::Ref<JS::Object> create_worker_host(JS::VM&, JS::Realm&, EventLoop&, bool global_module_search,
    bool require_module, std::vector<std::string> const& require_preloads,
    std::vector<std::string> const& import_preloads);
}
