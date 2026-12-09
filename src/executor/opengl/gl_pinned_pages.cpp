#include "executor/opengl/gl_pinned_pages.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/opengl/gl_batch_progress.hpp"
#include "executor/source_memory.hpp"

namespace av {

GlPinnedPages::GlPinnedPages(BlockSource &blocks)
    : lock_(), clock_(), pins_(blocks, Pool::paged), members_{}, count_(0u), ends_(0u), live_(0u), ending_(0u), kept_(0u),
      room_(false)
{
    AV_SCOPE("GlPinnedPages::GlPinnedPages");
}

bool GlPinnedPages::join(const GlBatchProgress &member)
{
    AV_SCOPE("GlPinnedPages::join");
    lock_.acquire();
    bool joined = false;
    for (uint32_t index = 0u; index < count_ && !joined; index++) joined = members_[index] == &member;
    if (!joined && count_ < most_members) {
        members_[count_++] = &member;
        __atomic_store_n(&room_, false, __ATOMIC_RELEASE);
        joined = true;
    }
    lock_.release();
    return joined;
}

// A member parts when its context is closed or leaked. A leaked context is never known to be torn down, so when the
// member's progress does not cover the moment it parts, its work may still read any page pinned now, and every such pin
// is kept for good. With the last member the group's contexts are gone, and every other pin with them.
void GlPinnedPages::part(const GlBatchProgress &member)
{
    AV_SCOPE("GlPinnedPages::part");
    lock_.acquire();
    for (uint32_t index = 0u; index < count_; index++) {
        if (members_[index] != &member) continue;
        if (!member.covers(clock_.now_nanoseconds())) keep_all_locked();
        members_[index] = members_[--count_];
        members_[count_] = nullptr;
        if (count_ == 0u) give_back_all_locked();
        break;
    }
    lock_.release();
}

// Asked before the GL is: a call asks the lock only when the room kept ahead could not be made.
Status GlPinnedPages::room()
{
    AV_SCOPE("GlPinnedPages::room");
    if (__atomic_load_n(&room_, __ATOMIC_ACQUIRE)) return Status::ok;
    lock_.acquire();
    spare_locked();
    const bool spared = __atomic_load_n(&room_, __ATOMIC_RELAXED);
    lock_.release();
    return spared ? Status::ok : Status::no_memory;
}

void GlPinnedPages::spare_locked()
{
    AV_SCOPE("GlPinnedPages::spare_locked");
    const bool spared = pins_.reserve(pins_.count() + count_) == Status::ok;
    __atomic_store_n(&room_, spared, __ATOMIC_RELEASE);
}

// The GL took the pin, so the reference the caller holds is kept: in the room kept ahead, or, when the call made no room,
// for as long as the executor runs, since the GL reads the pages until the buffer's store is replaced.
void GlPinnedPages::pin(uint32_t buffer, SourceMemory &pages)
{
    AV_SCOPE("GlPinnedPages::pin");
    lock_.acquire();
    end_locked(buffer);
    uint32_t slot = 0u;
    if (pins_.insert(buffer, Pin{&pages, 0u}, slot) == Status::ok) {
        __atomic_store_n(&live_, live_ + 1u, __ATOMIC_RELEASE);
        spare_locked();
    } else {
        kept_++;
    }
    lock_.release();
}

// Pages the GL never took: nothing reads them.
void GlPinnedPages::give_back(SourceMemory &pages)
{
    AV_SCOPE("GlPinnedPages::give_back");
    pages.owner()->release(pages);
}

void GlPinnedPages::end(int32_t count, const uint32_t *buffers)
{
    AV_SCOPE("GlPinnedPages::end");
    if (buffers == nullptr || __atomic_load_n(&live_, __ATOMIC_ACQUIRE) == 0u) return;
    lock_.acquire();
    for (int32_t at = 0; at < count; at++) end_locked(buffers[at]);
    lock_.release();
}

// The ended pin takes the row its live one leaves, so ending one never asks for memory.
void GlPinnedPages::end_locked(uint32_t buffer)
{
    AV_SCOPE("GlPinnedPages::end_locked");
    Pin live = {nullptr, 0u};
    if (!pins_.take(buffer, live)) return;
    __atomic_store_n(&live_, live_ - 1u, __ATOMIC_RELEASE);
    uint32_t slot = 0u;
    if (pins_.insert(ended_key | ends_++, Pin{live.pages_, clock_.now_nanoseconds()}, slot) != Status::ok) {
        kept_++;
        return;
    }
    __atomic_store_n(&ending_, ending_ + 1u, __ATOMIC_RELEASE);
}

void GlPinnedPages::reclaim()
{
    AV_SCOPE("GlPinnedPages::reclaim");
    if (__atomic_load_n(&ending_, __ATOMIC_ACQUIRE) == 0u) return;
    lock_.acquire();
    const uint32_t given = pins_.erase_if([this](uint64_t key, const Pin &pin) {
        if ((key & ended_key) == 0u || !passed_locked(pin.ended_at_)) return false;
        pin.pages_->owner()->release(*pin.pages_);
        return true;
    });
    __atomic_store_n(&ending_, ending_ - given, __ATOMIC_RELEASE);
    lock_.release();
}

bool GlPinnedPages::passed_locked(uint64_t moment) const
{
    AV_SCOPE("GlPinnedPages::passed_locked");
    for (uint32_t index = 0u; index < count_; index++)
        if (!members_[index]->covers(moment)) return false;
    return true;
}

// The pins leave the table, so no end or reclaim reaches them, and their references are never given back.
void GlPinnedPages::keep_all_locked()
{
    AV_SCOPE("GlPinnedPages::keep_all_locked");
    kept_ += pins_.erase_if([](uint64_t, const Pin &) { return true; });
    __atomic_store_n(&live_, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&ending_, 0u, __ATOMIC_RELEASE);
}

void GlPinnedPages::give_back_all_locked()
{
    AV_SCOPE("GlPinnedPages::give_back_all_locked");
    pins_.erase_if([](uint64_t, const Pin &pin) {
        pin.pages_->owner()->release(*pin.pages_);
        return true;
    });
    __atomic_store_n(&live_, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&ending_, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&room_, false, __ATOMIC_RELEASE);
}

uint32_t GlPinnedPages::pinned()
{
    AV_SCOPE("GlPinnedPages::pinned");
    lock_.acquire();
    const uint32_t live = live_;
    lock_.release();
    return live;
}

uint32_t GlPinnedPages::ending()
{
    AV_SCOPE("GlPinnedPages::ending");
    lock_.acquire();
    const uint32_t waiting = ending_;
    lock_.release();
    return waiting;
}

uint32_t GlPinnedPages::kept_for_good()
{
    AV_SCOPE("GlPinnedPages::kept_for_good");
    lock_.acquire();
    const uint32_t kept = kept_;
    lock_.release();
    return kept;
}

bool GlPinnedPages::invariants_hold()
{
    AV_SCOPE("GlPinnedPages::invariants_hold");
    lock_.acquire();
    uint32_t live = 0u;
    uint32_t ended = 0u;
    bool     rows = true;
    pins_.for_each([&live, &ended, &rows](uint64_t key, const Pin &pin) {
        const bool is_ended = (key & ended_key) != 0u;
        live += is_ended ? 0u : 1u;
        ended += is_ended ? 1u : 0u;
        rows = rows && pin.pages_ != nullptr && (is_ended || (key <= UINT32_MAX && pin.ended_at_ == 0u));
    });
    bool members = count_ <= most_members;
    for (uint32_t index = 0u; index < most_members; index++)
        members = members && (index < count_) == (members_[index] != nullptr);
    const bool held = rows && members && live == live_ && ended == ending_ && pins_.invariants_hold();
    lock_.release();
    return held;
}

}
