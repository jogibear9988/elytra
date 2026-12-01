/** Keep the narrow Rust entry points in the same library as their LibJS VM. */

#include "ModuleGraph.h"
#include <LibJS/Embedding/ABI.h>
#include <LibJS/Module.h>
#include <LibJS/Runtime/VM.h>

extern "C" unsigned mite_inspect_module_graph(JSModule const*);
extern "C" JSObject* mite_module_namespace(JSVM*, JSModule const*);

namespace Mite {

ModuleGraphState inspect_module_graph(JS::Module const& module)
{
    return static_cast<ModuleGraphState>(
        mite_inspect_module_graph(reinterpret_cast<JSModule const*>(&module)));
}

GC::Ref<JS::Object> module_namespace(JS::VM& vm, JS::Module const& module)
{
    auto* object = mite_module_namespace(
        reinterpret_cast<JSVM*>(&vm), reinterpret_cast<JSModule const*>(&module));
    return *reinterpret_cast<JS::Object*>(object);
}

}
