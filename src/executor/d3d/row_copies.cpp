#include "executor/d3d/row_copies.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/d3d/cpu_features.hpp"
#include "executor/shim/host_memory_types.hpp"

namespace av {

#if defined(__x86_64__)
RowCopies::RowCopies() : copied_(), streamed_()
#else
RowCopies::RowCopies() : copied_()
#endif
{
    AV_SCOPE("RowCopies::RowCopies");
}

MappedRows &RowCopies::for_staging(const HostMemoryTypes &types, const CpuFeatures &cpu)
{
    AV_SCOPE("RowCopies::for_staging");
#if defined(__x86_64__)
    if (!types.snoops() && cpu.streaming_loads()) return streamed_;
#else
    static_cast<void>(types);
    static_cast<void>(cpu);
#endif
    return copied_;
}

MappedRows &RowCopies::plain()
{
    AV_SCOPE("RowCopies::plain");
    return copied_;
}

}
