#include "executor/host_ram_ledger.hpp"

#include "proto/context/host_ram_policy.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/host_memory_gauge.hpp"

namespace av {

HostRamLedger::HostRamLedger()
    : budget_(0u), gauge_(nullptr), floor_(0u), stamp_(never), available_(unread), seen_(never), credit_(0u),
      unseen_(0u), relieved_(never), tight_refusals_(0u), video_(0u)
{
    AV_SCOPE("HostRamLedger::HostRamLedger");
}

void HostRamLedger::budget(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::budget");
    budget_ = bytes;
    set_cap(bytes == 0u ? UINT64_MAX : bytes);
}

uint64_t HostRamLedger::budget() const
{
    AV_SCOPE("HostRamLedger::budget");
    return budget_;
}

void HostRamLedger::watch(HostMemoryGauge *gauge)
{
    AV_SCOPE("HostRamLedger::watch");
    __atomic_store_n(&gauge_, gauge, __ATOMIC_RELEASE);
}

void HostRamLedger::floor(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::floor");
    __atomic_store_n(&stamp_, never, __ATOMIC_RELAXED);
    __atomic_store_n(&floor_, bytes, __ATOMIC_RELEASE);
}

uint64_t HostRamLedger::floor() const
{
    AV_SCOPE("HostRamLedger::floor");
    return __atomic_load_n(&floor_, __ATOMIC_ACQUIRE);
}

uint64_t HostRamLedger::available() const
{
    AV_SCOPE("HostRamLedger::available");
    const uint64_t left = __atomic_load_n(&available_, __ATOMIC_RELAXED);
    return left == unread ? never : left;
}

uint64_t HostRamLedger::credit() const
{
    AV_SCOPE("HostRamLedger::credit");
    return __atomic_load_n(&credit_, __ATOMIC_RELAXED);
}

uint64_t HostRamLedger::tight_refusals() const
{
    AV_SCOPE("HostRamLedger::tight_refusals");
    return __atomic_load_n(&tight_refusals_, __ATOMIC_RELAXED);
}

uint64_t HostRamLedger::unseen() const
{
    AV_SCOPE("HostRamLedger::unseen");
    return __atomic_load_n(&unseen_, __ATOMIC_RELAXED);
}

// What the host's swap takes of memory an application evicted: half of what is free there, the other half being the
// host's own. Evicted memory is memory its application does not use, which is what a kernel moves to swap first.
uint64_t HostRamLedger::swap_room()
{
    AV_SCOPE("HostRamLedger::swap_room");
    HostMemoryGauge *const gauge = __atomic_load_n(&gauge_, __ATOMIC_ACQUIRE);
    uint64_t               free_now = 0u;
    if (gauge == nullptr || !gauge->swap_free(free_now)) return 0u;
    return free_now / 2u;
}

uint64_t HostRamLedger::admissible() const
{
    AV_SCOPE("HostRamLedger::admissible");
    const uint64_t room = free_bytes();
    const uint64_t lowest = __atomic_load_n(&floor_, __ATOMIC_ACQUIRE);
    const uint64_t left = __atomic_load_n(&available_, __ATOMIC_RELAXED);
    if (__atomic_load_n(&gauge_, __ATOMIC_ACQUIRE) == nullptr || lowest == 0u || left >= unread) return room;
    const uint64_t above = left > lowest ? left - lowest : 0u;
    return above < room ? above : room;
}

bool HostRamLedger::take(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::take");
    return take_above(bytes, 0u);
}

// Video memory that is the host's RAM leaves the staging share above the floor to the system memory of applications.
bool HostRamLedger::take_video(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::take_video");
    if (!take_above(bytes, staging_kept())) return false;
    note_video(bytes);
    return true;
}

uint64_t HostRamLedger::admissible_video() const
{
    AV_SCOPE("HostRamLedger::admissible_video");
    const uint64_t room = admissible();
    if (__atomic_load_n(&gauge_, __ATOMIC_ACQUIRE) == nullptr || __atomic_load_n(&floor_, __ATOMIC_ACQUIRE) == 0u) return room;
    const uint64_t kept = staging_kept();
    return room > kept ? room - kept : 0u;
}

// The staging share is room kept for the system memory of applications. What they already hold of it is not kept
// a second time: an application that has its staging buffers is given the video memory behind them.
uint64_t HostRamLedger::staging_kept() const
{
    AV_SCOPE("HostRamLedger::staging_kept");
    const uint64_t held = used();
    const uint64_t video = this->video();
    const uint64_t other = held > video ? held - video : 0u;
    return other < HostRamPolicy::staging_share ? HostRamPolicy::staging_share - other : 0u;
}

void HostRamLedger::note_video(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::note_video");
    __atomic_fetch_add(&video_, bytes, __ATOMIC_RELAXED);
}

void HostRamLedger::drop_video(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::drop_video");
    uint64_t video = __atomic_load_n(&video_, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&video_, &video, bytes > video ? 0u : video - bytes, true, __ATOMIC_ACQ_REL,
                                        __ATOMIC_RELAXED)) {
    }
}

uint64_t HostRamLedger::video() const
{
    AV_SCOPE("HostRamLedger::video");
    return __atomic_load_n(&video_, __ATOMIC_ACQUIRE);
}

bool HostRamLedger::take_above(uint64_t bytes, uint64_t above)
{
    AV_SCOPE("HostRamLedger::take_above");
    const uint64_t covered = claim_passing(bytes);
    const uint64_t rest = bytes - covered;
    if (rest == 0u) return true;
    if (layout_excess(covered, rest)) {
        hold(rest);
        return true;
    }
    if (!admit(rest, above)) {
        __atomic_fetch_add(&tight_refusals_, 1u, __ATOMIC_RELAXED);
        refuse();
        relieve();
        return_passing(covered);
        return false;
    }
    if (ByteLedger::take(rest)) return true;
    restore(rest);
    return_passing(covered);
    return false;
}

bool HostRamLedger::take_session(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::take_session");
    const uint64_t covered = claim_passing(bytes);
    if (covered == bytes || ByteLedger::take(bytes - covered)) return true;
    return_passing(covered);
    return false;
}

void HostRamLedger::give(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::give");
    const uint64_t held = used();
    const uint64_t returned = bytes < held ? bytes : held;
    ByteLedger::give(bytes);
    if (returned == 0u || __atomic_load_n(&available_, __ATOMIC_RELAXED) >= unread) return;
    __atomic_fetch_add(&credit_, returned, __ATOMIC_RELAXED);
    restore(returned);
}

void HostRamLedger::hold(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::hold");
    ByteLedger::hold(bytes);
    uint64_t left = __atomic_load_n(&available_, __ATOMIC_ACQUIRE);
    while (left < unread) {
        const uint64_t next = left > bytes ? left - bytes : 0u;
        if (__atomic_compare_exchange_n(&available_, &left, next, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            __atomic_fetch_add(&unseen_, bytes - spend(bytes), __ATOMIC_RELAXED);
            return;
        }
    }
}

bool HostRamLedger::admit(uint64_t bytes, uint64_t above)
{
    AV_SCOPE("HostRamLedger::admit");
    HostMemoryGauge *const gauge = __atomic_load_n(&gauge_, __ATOMIC_ACQUIRE);
    const uint64_t         floor = __atomic_load_n(&floor_, __ATOMIC_ACQUIRE);
    if (gauge == nullptr || floor == 0u) return true;
    const uint64_t lowest = floor + above;
    const uint64_t now = gauge->now_ms();
    uint64_t       left = __atomic_load_n(&available_, __ATOMIC_ACQUIRE);
    if (left == unread) {
        read_first(now);
        left = __atomic_load_n(&available_, __ATOMIC_ACQUIRE);
    } else {
        uint64_t stamp = __atomic_load_n(&stamp_, __ATOMIC_ACQUIRE);
        if ((stamp == never || now - stamp >= refresh_ms) &&
            __atomic_compare_exchange_n(&stamp_, &stamp, now, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            refresh();
            left = __atomic_load_n(&available_, __ATOMIC_ACQUIRE);
        }
    }
    for (;;) {
        if (left == never) return true;
        if (left < bytes || left - bytes < lowest) return false;
        if (__atomic_compare_exchange_n(&available_, &left, left - bytes, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            __atomic_fetch_add(&unseen_, bytes - spend(bytes), __ATOMIC_RELAXED);
            return true;
        }
    }
}

void HostRamLedger::read_first(uint64_t now)
{
    AV_SCOPE("HostRamLedger::read_first");
    HostMemoryGauge *const gauge = __atomic_load_n(&gauge_, __ATOMIC_ACQUIRE);
    uint64_t               stamp = never;
    __atomic_compare_exchange_n(&stamp_, &stamp, now, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    uint64_t found = 0u;
    uint64_t first = never;
    if (gauge->available(found)) {
        __atomic_store_n(&seen_, found, __ATOMIC_RELAXED);
        const uint64_t owed = __atomic_load_n(&credit_, __ATOMIC_RELAXED);
        first = owed > largest - found ? largest : found + owed;
    }
    uint64_t expected = unread;
    __atomic_compare_exchange_n(&available_, &expected, first, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

void HostRamLedger::refresh()
{
    AV_SCOPE("HostRamLedger::refresh");
    HostMemoryGauge *const gauge = __atomic_load_n(&gauge_, __ATOMIC_ACQUIRE);
    const uint64_t         before = __atomic_load_n(&available_, __ATOMIC_ACQUIRE);
    uint64_t               found = 0u;
    if (!gauge->available(found)) return;
    const uint64_t last = __atomic_exchange_n(&seen_, found, __ATOMIC_RELAXED);
    if (last != never && found > last) static_cast<void>(spend(found - last));
    const uint64_t pending = __atomic_load_n(&unseen_, __ATOMIC_RELAXED);
    const uint64_t dropped = last != never && found < last ? last - found : 0u;
    const uint64_t shown = dropped < pending ? dropped : pending;
    if (shown != 0u) __atomic_fetch_sub(&unseen_, shown, __ATOMIC_RELAXED);
    const uint64_t owed = __atomic_load_n(&credit_, __ATOMIC_RELAXED);
    const uint64_t held = owed > largest - found ? largest : found + owed;
    const uint64_t read = pending - shown > held ? 0u : held - (pending - shown);
    uint64_t       left = before;
    for (;;) {
        const bool counted = left != never && before != never;
        uint64_t   next = read;
        if (counted && left < before) next = before - left > next ? 0u : next - (before - left);
        if (counted && left > before) next = left - before > largest - next ? largest : next + (left - before);
        if (__atomic_compare_exchange_n(&available_, &left, next, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    }
}

void HostRamLedger::relieve()
{
    AV_SCOPE("HostRamLedger::relieve");
    HostMemoryGauge *const gauge = __atomic_load_n(&gauge_, __ATOMIC_ACQUIRE);
    if (gauge == nullptr) return;
    const uint64_t now = gauge->now_ms();
    uint64_t       last = __atomic_load_n(&relieved_, __ATOMIC_RELAXED);
    if (last != never && now - last < relieve_ms) return;
    if (!__atomic_compare_exchange_n(&relieved_, &last, now, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
    gauge->relieve();
}

void HostRamLedger::restore(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::restore");
    uint64_t left = __atomic_load_n(&available_, __ATOMIC_RELAXED);
    while (left < unread) {
        const uint64_t back = bytes > largest - left ? largest : left + bytes;
        if (__atomic_compare_exchange_n(&available_, &left, back, true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
    }
}

uint64_t HostRamLedger::spend(uint64_t bytes)
{
    AV_SCOPE("HostRamLedger::spend");
    uint64_t owed = __atomic_load_n(&credit_, __ATOMIC_RELAXED);
    while (owed != 0u &&
           !__atomic_compare_exchange_n(&credit_, &owed, bytes < owed ? owed - bytes : 0u, true, __ATOMIC_ACQ_REL,
                                        __ATOMIC_RELAXED)) {
    }
    return bytes < owed ? bytes : owed;
}

}
