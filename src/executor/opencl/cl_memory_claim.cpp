#include "executor/opencl/cl_memory_claim.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opencl/cl_device_memory.hpp"

namespace av {

ClMemoryClaim::ClMemoryClaim() : owner_(nullptr), claimed_(0u), lent_(false)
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
    __atomic_store_n(&lent_, true, __ATOMIC_RELAXED);
    __atomic_store_n(&claimed_, claimed, __ATOMIC_RELEASE);
}

// Whichever of retire, take_back and destroyed takes the claim away is the one that settles it, once.
uint64_t ClMemoryClaim::retire()
{
    AV_SCOPE("ClMemoryClaim::retire");
    return __atomic_exchange_n(&claimed_, uint64_t{0}, __ATOMIC_ACQ_REL);
}

uint64_t ClMemoryClaim::take_back()
{
    AV_SCOPE("ClMemoryClaim::take_back");
    const uint64_t claimed = retire();
    __atomic_store_n(&lent_, false, __ATOMIC_RELEASE);
    return claimed;
}

bool ClMemoryClaim::lent() const
{
    AV_SCOPE("ClMemoryClaim::lent");
    return __atomic_load_n(&lent_, __ATOMIC_ACQUIRE);
}

uint64_t ClMemoryClaim::claimed() const
{
    AV_SCOPE("ClMemoryClaim::claimed");
    return __atomic_load_n(&claimed_, __ATOMIC_ACQUIRE);
}

void ClMemoryClaim::destroyed()
{
    AV_SCOPE("ClMemoryClaim::destroyed");
    if (owner_ == nullptr) return;
    const uint64_t claimed = retire();
    if (claimed != 0u) owner_->destroyed(claimed);
    __atomic_store_n(&lent_, false, __ATOMIC_RELEASE);
}

bool ClMemoryClaim::invariants_hold() const
{
    AV_SCOPE("ClMemoryClaim::invariants_hold");
    if (owner_ == nullptr) return claimed() == 0u && !lent();
    return lent() || claimed() == 0u;
}

}
