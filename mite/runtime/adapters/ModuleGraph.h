/** LibJS-owned module record inspection for Mite's synchronous module loader. */
#pragma once

#include <LibGC/Ptr.h>
#include <LibJS/Export.h>
#include <LibJS/Forward.h>

namespace Mite {

enum class ModuleGraphState : unsigned {
    Synchronous,
    Asynchronous,
    Evaluating,
    Incomplete,
};

JS_API ModuleGraphState inspect_module_graph(JS::Module const&);

JS_API GC::Ref<JS::Object> module_namespace(JS::VM&, JS::Module const&);

}
