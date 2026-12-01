/**
 * Shared source/path conversion helpers for the module loader. Native errors are translated at
 * the boundary rather than evaluated as JavaScript source.
 */

#pragma once
#include <LibGC/Cell.h>
#include <LibGC/CellAllocator.h>
#include <LibJS/Forward.h>
#include <string>

namespace Mite {
class ModuleSource final : public GC::Cell {
    GC_CELL(ModuleSource, GC::Cell);

    GC_DECLARE_ALLOCATOR(ModuleSource);

public:
    explicit ModuleSource(std::string identity, GC::Ptr<JS::Module> facade_target = {})
        : url(std::move(identity))
        , require_facade_target(facade_target)
    {
    }

    void visit_edges(GC::Cell::Visitor&) override;

    std::string const url;
    GC::Ptr<JS::Module> const require_facade_target;
};

}
