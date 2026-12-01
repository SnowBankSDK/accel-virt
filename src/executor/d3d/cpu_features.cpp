#include "executor/d3d/cpu_features.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

#if defined(__x86_64__)
CpuFeatures::CpuFeatures() : CpuFeatures(__builtin_cpu_supports("sse4.1") != 0)
#else
CpuFeatures::CpuFeatures() : CpuFeatures(false)
#endif
{
    AV_SCOPE("CpuFeatures::CpuFeatures");
}

CpuFeatures::CpuFeatures(bool streaming_loads) : streaming_loads_(streaming_loads)
{
    AV_SCOPE("CpuFeatures::CpuFeatures");
}

bool CpuFeatures::streaming_loads() const
{
    AV_SCOPE("CpuFeatures::streaming_loads");
    return streaming_loads_;
}

}
