#include "executor/opencl/cl_event_signals.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

extern "C" void CL_CALLBACK av_cl_event_completed(cl_event, cl_int, void *user_data)
{
    static_cast<ClEventRegistration *>(user_data)->completed();
}

ClEventSignals::ClEventSignals(BlockSource &blocks)
    : slots_(blocks, Pool::paged), cursor_(0u), generation_(1u), taken_(0u), signalled_(0u), stale_(0u), wake_()
{
    AV_SCOPE("ClEventSignals::ClEventSignals");
}

void ClEventSignals::bind(void (*signal)(void *context), void *context)
{
    AV_SCOPE("ClEventSignals::bind");
    wake_.bind(signal, context);
}

bool ClEventSignals::bound() const
{
    AV_SCOPE("ClEventSignals::bound");
    return wake_.bound();
}

ClEventRegistration *ClEventSignals::take()
{
    AV_SCOPE("ClEventSignals::take");
    const uint32_t made = slots_.slots();
    uint32_t       slot = KeyedSlots<uint32_t, ClEventRegistration>::no_slot;
    for (uint32_t looked = 0u; looked < made && slot == KeyedSlots<uint32_t, ClEventRegistration>::no_slot; looked++)
        if (!slots_.at((cursor_ + looked) % made)->lent()) slot = (cursor_ + looked) % made;
    if (slot == KeyedSlots<uint32_t, ClEventRegistration>::no_slot) {
        if (slots_.insert(made, ClEventRegistration(), slot) != Status::ok) return nullptr;
        slots_.at(slot)->bind(*this);
    }
    cursor_ = slot + 1u;
    ClEventRegistration *const taken = slots_.at(slot);
    taken->arm(__atomic_load_n(&generation_, __ATOMIC_ACQUIRE));
    __atomic_fetch_add(&taken_, 1u, __ATOMIC_ACQ_REL);
    return taken;
}

// The host driver runs the callback once the event reaches `type`, and it wakes the session; the registration it
// holds as the callback's user data is the session's until then. With no wake bound there is no one to wake.
cl_int ClEventSignals::watch(cl_event event, cl_int type)
{
    AV_SCOPE("ClEventSignals::watch");
    if (!bound()) return CL_INVALID_OPERATION;
    ClEventRegistration *const slot = take();
    if (slot == nullptr) return CL_OUT_OF_HOST_MEMORY;
    const cl_int registered = ::clSetEventCallback(event, type, &av_cl_event_completed, slot);
    if (registered != CL_SUCCESS) give_back(slot);
    return registered;
}

void ClEventSignals::give_back(ClEventRegistration *registration)
{
    AV_SCOPE("ClEventSignals::give_back");
    if (registration == nullptr || !registration->lent()) return;
    if (registration->disarm()) answered();
}

void ClEventSignals::answered()
{
    AV_SCOPE("ClEventSignals::answered");
    __atomic_fetch_sub(&taken_, 1u, __ATOMIC_ACQ_REL);
}

// A registration the host still holds stays lent: its callback may run long after the session it signalled ended,
// so the session only takes its generation away and a later take() leaves the slot alone until the callback has run.
void ClEventSignals::shut_down()
{
    AV_SCOPE("ClEventSignals::shut_down");
    __atomic_add_fetch(&generation_, uint64_t{1}, __ATOMIC_ACQ_REL);
    slots_.for_each([this](uint32_t, ClEventRegistration &registration) {
        if (registration.retire()) answered();
    });
    wake_.clear();
}

void ClEventSignals::signal_from_host(uint64_t generation)
{
    AV_SCOPE("ClEventSignals::signal_from_host");
    if (generation == 0u || generation != __atomic_load_n(&generation_, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_add(&stale_, uint64_t{1}, __ATOMIC_RELAXED);
        return;
    }
    if (wake_.raise()) __atomic_fetch_add(&signalled_, uint64_t{1}, __ATOMIC_RELAXED);
}

uint32_t ClEventSignals::outstanding() const
{
    AV_SCOPE("ClEventSignals::outstanding");
    return __atomic_load_n(&taken_, __ATOMIC_ACQUIRE);
}

uint64_t ClEventSignals::signalled() const
{
    AV_SCOPE("ClEventSignals::signalled");
    return __atomic_load_n(&signalled_, __ATOMIC_RELAXED);
}

uint64_t ClEventSignals::stale() const
{
    AV_SCOPE("ClEventSignals::stale");
    return __atomic_load_n(&stale_, __ATOMIC_RELAXED);
}

bool ClEventSignals::invariants_hold() const
{
    AV_SCOPE("ClEventSignals::invariants_hold");
    if (generation_ == 0u) return false;
    uint32_t taken = 0u;
    bool     holds = true;
    slots_.for_each([this, &taken, &holds](uint32_t, const ClEventRegistration &registration) {
        holds = holds && registration.invariants_hold();
        if (registration.generation() == 0u) return;
        holds = holds && registration.generation() == generation_;
        ++taken;
    });
    return holds && taken == taken_;
}

}
