#include "executor/opencl/cl_freed_memory.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

ClFreedMemory::ClFreedMemory() : total_(0u)
{
    AV_SCOPE("ClFreedMemory::ClFreedMemory");
}

void ClFreedMemory::add(uint64_t reach)
{
    AV_SCOPE("ClFreedMemory::add");
    uint64_t seen = __atomic_load_n(&total_, __ATOMIC_RELAXED);
    uint64_t next = 0u;
    do {
        next = reach > saturated - seen ? saturated : seen + reach;
    } while (!__atomic_compare_exchange_n(&total_, &seen, next, true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
}

uint64_t ClFreedMemory::add_object(uint64_t bytes)
{
    AV_SCOPE("ClFreedMemory::add_object");
    if (bytes == 0u) return 0u;
    uint64_t reach = saturated >> 1;
    if (bytes <= (saturated >> 2)) {
        uint64_t rounded = 1u;
        while (rounded < bytes) rounded <<= 1;
        reach = rounded << 1;
    }
    add(reach);
    return reach;
}

uint64_t ClFreedMemory::total() const
{
    AV_SCOPE("ClFreedMemory::total");
    return __atomic_load_n(&total_, __ATOMIC_ACQUIRE);
}

}
