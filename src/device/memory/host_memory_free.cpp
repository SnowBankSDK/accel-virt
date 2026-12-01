#include "device/memory/host_memory_free.hpp"

#include "core/trace/function_scope.hpp"
#include "device/context/context_plane.hpp"
#include "device/threading/errand_pool.hpp"

namespace av {

HostMemoryFree::HostMemoryFree(ErrandPool<HostMemoryFree> &pool, ContextPlane &plane, uint64_t key)
    : pool_(pool), plane_(plane), key_(key)
{
    AV_SCOPE("HostMemoryFree::HostMemoryFree");
    detach();
}

void HostMemoryFree::run()
{
    AV_SCOPE("HostMemoryFree::run");
    plane_.free_memory(key_);
}

void HostMemoryFree::finish(bool)
{
    AV_SCOPE("HostMemoryFree::finish");
    pool_.release(*this);
}

}
