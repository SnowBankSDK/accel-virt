#include "executor/opencl/cl_lent_record.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opencl/cl_callback_owner.hpp"

#include <sched.h>

extern "C" void CL_CALLBACK av_cl_lent_memory_freed(cl_mem, void *user_data)
{
    static_cast<av::ClLentRecord *>(user_data)->returned();
}

extern "C" void CL_CALLBACK av_cl_lent_event_reached(cl_event, cl_int, void *user_data)
{
    static_cast<av::ClLentRecord *>(user_data)->returned();
}

namespace av {

ClLentRecord::ClLentRecord() : owner_(nullptr), carried_(0u), late_(0u), state_(0u)
{
    AV_SCOPE("ClLentRecord::ClLentRecord");
}

void ClLentRecord::bind(ClCallbackOwner &owner)
{
    AV_SCOPE("ClLentRecord::bind");
    owner_ = &owner;
}

void ClLentRecord::lend(uint64_t carried)
{
    AV_SCOPE("ClLentRecord::lend");
    __atomic_store_n(&state_, lent_to_driver, __ATOMIC_RELAXED);
    __atomic_store_n(&carried_, carried, __ATOMIC_RELEASE);
}

// Whichever of retire, take_back and returned takes what the record carries away is the one that settles it, once.
// Taking it is sequentially consistent with the callback's mark that it is giving back, so an owner whose retire found
// it already taken sees the callback that took it until it is done.
uint64_t ClLentRecord::retire()
{
    AV_SCOPE("ClLentRecord::retire");
    return __atomic_exchange_n(&carried_, uint64_t{0}, __ATOMIC_SEQ_CST);
}

uint64_t ClLentRecord::take_back()
{
    AV_SCOPE("ClLentRecord::take_back");
    const uint64_t carried = retire();
    __atomic_store_n(&state_, 0u, __ATOMIC_RELEASE);
    return carried;
}

// Giving back is a few atomic operations on the owner, so the wait is short.
void ClLentRecord::settle() const
{
    AV_SCOPE("ClLentRecord::settle");
    while ((__atomic_load_n(&state_, __ATOMIC_SEQ_CST) & giving_back) != 0u) sched_yield();
}

bool ClLentRecord::lent() const
{
    AV_SCOPE("ClLentRecord::lent");
    return (__atomic_load_n(&state_, __ATOMIC_ACQUIRE) & lent_to_driver) != 0u;
}

uint64_t ClLentRecord::carried() const
{
    AV_SCOPE("ClLentRecord::carried");
    return __atomic_load_n(&carried_, __ATOMIC_ACQUIRE);
}

uint64_t ClLentRecord::late() const
{
    AV_SCOPE("ClLentRecord::late");
    return __atomic_load_n(&late_, __ATOMIC_RELAXED);
}

// One store hands the record back and leaves the owner: past it the callback touches neither.
void ClLentRecord::returned()
{
    AV_SCOPE("ClLentRecord::returned");
    if (owner_ == nullptr) return;
    __atomic_fetch_or(&state_, giving_back, __ATOMIC_SEQ_CST);
    const uint64_t carried = retire();
    if (carried != 0u) owner_->returned(carried);
    else __atomic_fetch_add(&late_, uint64_t{1}, __ATOMIC_RELAXED);
    __atomic_store_n(&state_, 0u, __ATOMIC_RELEASE);
}

bool ClLentRecord::invariants_hold() const
{
    AV_SCOPE("ClLentRecord::invariants_hold");
    if (owner_ == nullptr) return carried() == 0u && __atomic_load_n(&state_, __ATOMIC_ACQUIRE) == 0u && late() == 0u;
    return lent() || carried() == 0u;
}

}
