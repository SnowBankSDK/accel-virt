#include "executor/vram_ledger.hpp"

#include "core/trace/function_scope.hpp"
#include "core/platform/thread_lock_hold.hpp"
#include "executor/host_ram_ledger.hpp"
#include "executor/vram_budget_source.hpp"
#include "proto/context/host_ram_policy.hpp"

#include <time.h>

namespace av {

VramLedger::VramLedger()
    : total_(0u), told_(0u), policy_(), source_(nullptr), host_(nullptr), stamp_(0u), driver_budget_(0u), driver_usage_(0u),
      spill_(nullptr), paged_(0u), spilled_(0u), paging_()
{
    AV_SCOPE("VramLedger::VramLedger");
}

void VramLedger::learn(uint64_t total)
{
    AV_SCOPE("VramLedger::learn");
    total_ = total;
    recompute();
}

// The video memory the guest was told of a GPU whose memory is the host's RAM, sized by what the host had available
// when the VM started: the cap is no more than it, so that every API reports and enforces the figure Windows has.
void VramLedger::tell(uint64_t bytes)
{
    AV_SCOPE("VramLedger::tell");
    told_ = bytes;
    recompute();
}

void VramLedger::share_host_ram(HostRamLedger *host)
{
    AV_SCOPE("VramLedger::share_host_ram");
    host_ = host;
    spill_ = host;
    recompute();
}

// The host's RAM takes what a discrete GPU's driver pages out of its video memory.
void VramLedger::spill_to(HostRamLedger *host)
{
    AV_SCOPE("VramLedger::spill_to");
    spill_ = host;
}

bool VramLedger::shares_host_ram() const
{
    AV_SCOPE("VramLedger::shares_host_ram");
    return host_ != nullptr;
}

uint64_t VramLedger::policy_cap() const
{
    AV_SCOPE("VramLedger::policy_cap");
    if (total_ == 0u) return UINT64_MAX;
    const uint64_t policy = policy_.cap_for(total_);
    const uint64_t host = host_ != nullptr ? HostRamPolicy().video_share_of(host_->budget()) : 0u;
    const uint64_t cap = host != 0u && host < policy ? host : policy;
    return host_ != nullptr && told_ != 0u && told_ < cap ? told_ : cap;
}

void VramLedger::reserve_vram(uint32_t mib)
{
    AV_SCOPE("VramLedger::reserve_vram");
    policy_ = VramPolicy(mib);
    recompute();
}

void VramLedger::recompute()
{
    AV_SCOPE("VramLedger::recompute");
    set_cap(policy_cap());
    __atomic_store_n(&stamp_, 0u, __ATOMIC_RELAXED);
}

// Answers the source followed before, so whoever stops the ledger following can put it back. The cap is the policy's
// until a new source is read at the next take, and for good with none.
VramBudgetSource *VramLedger::follow(VramBudgetSource *source)
{
    AV_SCOPE("VramLedger::follow");
    VramBudgetSource *const before = __atomic_exchange_n(&source_, source, __ATOMIC_ACQ_REL);
    recompute();
    return before;
}

bool VramLedger::take(uint64_t bytes)
{
    AV_SCOPE("VramLedger::take");
    return take_past_passing(bytes, false);
}

bool VramLedger::take_session(uint64_t bytes)
{
    AV_SCOPE("VramLedger::take_session");
    return take_past_passing(bytes, true);
}

bool VramLedger::take_past_passing(uint64_t bytes, bool session)
{
    AV_SCOPE("VramLedger::take_past_passing");
    refresh();
    const uint64_t covered = claim_passing(bytes);
    const uint64_t rest = bytes - covered;
    if (!session && layout_excess(covered, rest)) {
        hold(rest);
    } else if (rest != 0u && (!ByteLedger::take(rest) || !charge_host(rest, session))) {
        return_passing(covered);
        return false;
    }
    if (settle_spill()) return true;
    give(rest);
    return_passing(covered);
    return false;
}

bool VramLedger::charge_host(uint64_t bytes, bool session)
{
    AV_SCOPE("VramLedger::charge_host");
    if (host_ == nullptr) return true;
    if (!session && host_->take_video(bytes)) return true;
    if (session && host_->take_session(bytes)) {
        host_->note_video(bytes);
        return true;
    }
    ByteLedger::give(bytes);
    return false;
}

void VramLedger::give(uint64_t bytes)
{
    AV_SCOPE("VramLedger::give");
    const uint64_t held = used();
    ByteLedger::give(bytes);
    if (host_ != nullptr) {
        host_->give(bytes < held ? bytes : held);
        host_->drop_video(bytes < held ? bytes : held);
    }
    static_cast<void>(settle_spill());
}

// Memory an application evicted stays allocated: a discrete GPU's driver moves it to the host's RAM only when the
// video memory is wanted for something else. So evicted bytes cost no video memory, and cost the host's RAM what
// the video memory in use and the evicted bytes together exceed the cap by, which is what the driver has to move.
// Where the video memory is the host's RAM the host moves evicted bytes to its swap, as Windows moves them to its
// page file: they cost the host's RAM what its swap has no room for.
void VramLedger::paged_out(uint64_t bytes)
{
    AV_SCOPE("VramLedger::paged_out");
    {
        const ThreadLockHold held(paging_);
        paged_ = bytes > UINT64_MAX - paged_ ? UINT64_MAX : paged_ + bytes;
    }
    static_cast<void>(settle_spill());
}

void VramLedger::paged_back(uint64_t bytes)
{
    AV_SCOPE("VramLedger::paged_back");
    {
        const ThreadLockHold held(paging_);
        paged_ -= bytes < paged_ ? bytes : paged_;
    }
    static_cast<void>(settle_spill());
}

// False when the host's RAM has no room for what the driver would have to move there: the caller gives back what it
// took. Giving back never fails.
bool VramLedger::settle_spill()
{
    AV_SCOPE("VramLedger::settle_spill");
    const ThreadLockHold held(paging_);
    if (paged_ == 0u && spilled_ == 0u) return true;
    const uint64_t cap = this->cap();
    const uint64_t held_bytes = used();
    const uint64_t all = paged_ > UINT64_MAX - held_bytes ? UINT64_MAX : held_bytes + paged_;
    const uint64_t over = all > cap ? all - cap : 0u;
    const uint64_t room = host_ != nullptr ? host_->swap_room() : 0u;
    const uint64_t unswapped = paged_ > room ? paged_ - room : 0u;
    const uint64_t target = host_ != nullptr ? unswapped : over;
    if (target > spilled_) {
        if (spill_ != nullptr && !spill_->take(target - spilled_)) return false;
        spilled_ = target;
    } else if (target < spilled_) {
        if (spill_ != nullptr) spill_->give(spilled_ - target);
        spilled_ = target;
    }
    return true;
}

uint64_t VramLedger::paged() const
{
    AV_SCOPE("VramLedger::paged");
    const ThreadLockHold held(paging_);
    return paged_;
}

uint64_t VramLedger::spilled() const
{
    AV_SCOPE("VramLedger::spilled");
    const ThreadLockHold held(paging_);
    return spilled_;
}

void VramLedger::hold(uint64_t bytes)
{
    AV_SCOPE("VramLedger::hold");
    ByteLedger::hold(bytes);
    if (host_ == nullptr) return;
    host_->hold(bytes);
    host_->note_video(bytes);
}

uint64_t VramLedger::admissible() const
{
    AV_SCOPE("VramLedger::admissible");
    const uint64_t room = free_bytes();
    if (host_ == nullptr) return room;
    const uint64_t host = host_->admissible_video();
    return host < room ? host : room;
}

void VramLedger::refresh()
{
    AV_SCOPE("VramLedger::refresh");
    VramBudgetSource *const source = __atomic_load_n(&source_, __ATOMIC_ACQUIRE);
    // A GPU whose memory is the host's RAM has that RAM judged by the host RAM ledger, which counts what was given back
    // and not shown yet and what was taken and not touched yet. Its driver's budget is the host's free memory of this
    // instant: it refuses a session the room the one before it just gave back, and admits room nothing can back.
    if (source == nullptr || total_ == 0u || host_ != nullptr) return;
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC_COARSE, &now);
    const uint64_t ms = static_cast<uint64_t>(now.tv_sec) * 1000u + static_cast<uint64_t>(now.tv_nsec) / 1000000u + 1u;
    uint64_t       stamp = __atomic_load_n(&stamp_, __ATOMIC_RELAXED);
    if (stamp != 0u && ms - stamp < 200u) return;
    if (!__atomic_compare_exchange_n(&stamp_, &stamp, ms, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
    uint64_t budget = 0u;
    uint64_t usage = 0u;
    const uint64_t policy = policy_cap();
    if (!source->device_local(budget, usage)) {
        set_cap(policy);
        return;
    }
    __atomic_store_n(&driver_budget_, budget, __ATOMIC_RELAXED);
    __atomic_store_n(&driver_usage_, usage, __ATOMIC_RELAXED);
    const uint64_t mine = used();
    // The budget is expected to shrink with free memory: a fixed one with no usage lets the cap grow with what is held.
    // Only charged bytes are added back: the driver counts a reservation's idle room free, so adding it back too
    // would let another session be admitted into the room the reservation was promised.
    // Evicted bytes are still the driver's usage and no longer the ledger's: they are added back with the charged.
    const uint64_t paged = this->paged();
    const uint64_t allocated = charged() > UINT64_MAX - paged ? UINT64_MAX : charged() + paged;
    const uint64_t room = budget > usage ? budget - usage + allocated : allocated;
    const uint64_t followed = room < policy ? room : policy;
    set_cap(followed < mine ? mine : followed);
}

uint64_t VramLedger::advertised() const
{
    AV_SCOPE("VramLedger::advertised");
    return policy_cap();
}

uint64_t VramLedger::driver_budget() const
{
    AV_SCOPE("VramLedger::driver_budget");
    return __atomic_load_n(&driver_budget_, __ATOMIC_RELAXED);
}

uint64_t VramLedger::driver_usage() const
{
    AV_SCOPE("VramLedger::driver_usage");
    return __atomic_load_n(&driver_usage_, __ATOMIC_RELAXED);
}

uint64_t VramLedger::total() const
{
    AV_SCOPE("VramLedger::total");
    return total_;
}

bool VramLedger::invariants_hold() const
{
    AV_SCOPE("VramLedger::invariants_hold");
    if (reserved() > used()) return false;
    if (source_ != nullptr) return true;
    return cap() == policy_cap();
}

}
