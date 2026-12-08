#include "executor/opencl/cl_event_registration.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opencl/cl_event_signals.hpp"

namespace av {

ClEventRegistration::ClEventRegistration() : owner_(nullptr), generation_(0u), lent_(false)
{
    AV_SCOPE("ClEventRegistration::ClEventRegistration");
}

void ClEventRegistration::bind(ClEventSignals &owner)
{
    AV_SCOPE("ClEventRegistration::bind");
    owner_ = &owner;
}

void ClEventRegistration::arm(uint64_t generation)
{
    AV_SCOPE("ClEventRegistration::arm");
    __atomic_store_n(&lent_, true, __ATOMIC_RELAXED);
    __atomic_store_n(&generation_, generation, __ATOMIC_RELEASE);
}

// Whichever of retire, disarm and completed takes the generation away counts the registration answered, once.
bool ClEventRegistration::retire()
{
    AV_SCOPE("ClEventRegistration::retire");
    return __atomic_exchange_n(&generation_, uint64_t{0}, __ATOMIC_ACQ_REL) != 0u;
}

bool ClEventRegistration::disarm()
{
    AV_SCOPE("ClEventRegistration::disarm");
    const bool held = retire();
    __atomic_store_n(&lent_, false, __ATOMIC_RELEASE);
    return held;
}

bool ClEventRegistration::lent() const
{
    AV_SCOPE("ClEventRegistration::lent");
    return __atomic_load_n(&lent_, __ATOMIC_ACQUIRE);
}

uint64_t ClEventRegistration::generation() const
{
    AV_SCOPE("ClEventRegistration::generation");
    return __atomic_load_n(&generation_, __ATOMIC_ACQUIRE);
}

void ClEventRegistration::completed()
{
    AV_SCOPE("ClEventRegistration::completed");
    if (owner_ == nullptr) return;
    const uint64_t generation = __atomic_exchange_n(&generation_, uint64_t{0}, __ATOMIC_ACQ_REL);
    owner_->signal_from_host(generation);
    if (generation != 0u) owner_->answered();
    __atomic_store_n(&lent_, false, __ATOMIC_RELEASE);
}

bool ClEventRegistration::invariants_hold() const
{
    AV_SCOPE("ClEventRegistration::invariants_hold");
    if (owner_ == nullptr) return generation_ == 0u && !lent_;
    return lent_ || generation_ == 0u;
}

}
