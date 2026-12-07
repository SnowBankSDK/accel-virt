#include "icd/vulkan/fence_watch_epoch.hpp"

#include "core/trace/function_scope.hpp"

namespace av::icd {

FenceWatchEpoch::FenceWatchEpoch() : epoch_(0u), waiters_(0u)
{
    AV_SCOPE("FenceWatchEpoch::FenceWatchEpoch");
}

void FenceWatchEpoch::enter()
{
    AV_SCOPE("FenceWatchEpoch::enter");
    __atomic_add_fetch(&waiters_, 1u, __ATOMIC_SEQ_CST);
}

void FenceWatchEpoch::leave()
{
    AV_SCOPE("FenceWatchEpoch::leave");
    __atomic_sub_fetch(&waiters_, 1u, __ATOMIC_SEQ_CST);
}

uint64_t FenceWatchEpoch::current() const
{
    AV_SCOPE("FenceWatchEpoch::current");
    return __atomic_load_n(&epoch_, __ATOMIC_SEQ_CST);
}

// Called after the reset or destroy is on the wire. A wait enters before it reads the epoch and sends its arm, so a
// watch the host could have cancelled always has a waiter counted here; with none, nobody needs to know.
bool FenceWatchEpoch::cancel()
{
    AV_SCOPE("FenceWatchEpoch::cancel");
    if (__atomic_load_n(&waiters_, __ATOMIC_SEQ_CST) == 0u) return false;
    __atomic_add_fetch(&epoch_, 1u, __ATOMIC_SEQ_CST);
    return true;
}

bool FenceWatchEpoch::invariants_hold() const
{
    AV_SCOPE("FenceWatchEpoch::invariants_hold");
    return __atomic_load_n(&waiters_, __ATOMIC_SEQ_CST) < 0x80000000u;
}

}
