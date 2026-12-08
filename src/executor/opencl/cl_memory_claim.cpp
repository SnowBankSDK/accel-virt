#include "executor/opencl/cl_memory_claim.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opencl/cl_device_memory.hpp"

#include <sched.h>

namespace av {

ClMemoryClaim::ClMemoryClaim() : owner_(nullptr), claimed_(0u), state_(0u)
{
    AV_SCOPE("ClMemoryClaim::ClMemoryClaim");
}

void ClMemoryClaim::bind(ClDeviceMemory &owner)
{
    AV_SCOPE("ClMemoryClaim::bind");
    owner_ = &owner;
}

void ClMemoryClaim::lend(uint64_t claimed)
{
    AV_SCOPE("ClMemoryClaim::lend");
    __atomic_store_n(&state_, lent_to_driver, __ATOMIC_RELAXED);
    __atomic_store_n(&claimed_, claimed, __ATOMIC_RELEASE);
}

// Whichever of retire, take_back and destroyed takes the claim away is the one that settles it, once. Taking it is
// sequentially consistent with the callback's mark that it is giving back, so an owner whose retire found the claim
// already taken sees the callback that took it until it is done.
uint64_t ClMemoryClaim::retire()
{
    AV_SCOPE("ClMemoryClaim::retire");
    return __atomic_exchange_n(&claimed_, uint64_t{0}, __ATOMIC_SEQ_CST);
}

uint64_t ClMemoryClaim::take_back()
{
    AV_SCOPE("ClMemoryClaim::take_back");
    const uint64_t claimed = retire();
    __atomic_store_n(&state_, 0u, __ATOMIC_RELEASE);
    return claimed;
}

// Giving a claim back is a few atomic operations on the owner and its ledgers, so the wait is short.
void ClMemoryClaim::settle() const
{
    AV_SCOPE("ClMemoryClaim::settle");
    while ((__atomic_load_n(&state_, __ATOMIC_SEQ_CST) & giving_back) != 0u) sched_yield();
}

bool ClMemoryClaim::lent() const
{
    AV_SCOPE("ClMemoryClaim::lent");
    return (__atomic_load_n(&state_, __ATOMIC_ACQUIRE) & lent_to_driver) != 0u;
}

uint64_t ClMemoryClaim::claimed() const
{
    AV_SCOPE("ClMemoryClaim::claimed");
    return __atomic_load_n(&claimed_, __ATOMIC_ACQUIRE);
}

// One store hands the record back and leaves the owner: past it the callback touches neither.
void ClMemoryClaim::destroyed()
{
    AV_SCOPE("ClMemoryClaim::destroyed");
    if (owner_ == nullptr) return;
    __atomic_fetch_or(&state_, giving_back, __ATOMIC_SEQ_CST);
    const uint64_t claimed = retire();
    if (claimed != 0u) owner_->destroyed(claimed);
    __atomic_store_n(&state_, 0u, __ATOMIC_RELEASE);
}

bool ClMemoryClaim::invariants_hold() const
{
    AV_SCOPE("ClMemoryClaim::invariants_hold");
    if (owner_ == nullptr) return claimed() == 0u && __atomic_load_n(&state_, __ATOMIC_ACQUIRE) == 0u;
    return lent() || claimed() == 0u;
}

}
