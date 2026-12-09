#ifndef AV_GL_PINNED_PAGES_HPP
#define AV_GL_PINNED_PAGES_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"
#include "device/shim/posix_lock.hpp"
#include "executor/monotonic_clock.hpp"

#include <stdint.h>

namespace av {

class BlockSource;
class GlBatchProgress;
class SourceMemory;

// The pages under one share group's pins, which its GL reads through the executor's own mapping of the lent memory
// (AMD_pinned_memory): each pin holds a reference on that memory, so the mapping stays whatever the guest does with it.
// A pin ends when its buffer's store is replaced or the buffer is deleted, and any context of the group may still run
// work it issued before then, so the reference goes back only once every member has finished that work
// (GlBatchProgress::covers); a member that parts without its work known finished keeps them for good. Room for one more
// pin per member is kept ahead, since a context has one pin call open at a time, so a pin the GL took is always kept.
class GlPinnedPages {
public:
    static constexpr uint32_t most_members = 64u;

    explicit GlPinnedPages(BlockSource &blocks);
    GlPinnedPages(const GlPinnedPages &) = delete;
    GlPinnedPages &operator=(const GlPinnedPages &) = delete;

    [[nodiscard]] bool   join(const GlBatchProgress &member);
    void                 part(const GlBatchProgress &member);
    [[nodiscard]] Status room();
    void                 pin(uint32_t buffer, SourceMemory &pages);
    void                 give_back(SourceMemory &pages);
    void                 end(int32_t count, const uint32_t *buffers);
    void                 reclaim();
    uint32_t             pinned();
    uint32_t             ending();
    uint32_t             kept_for_good();

    bool invariants_hold();

private:
    static constexpr uint64_t ended_key = uint64_t{1} << 63u;

    struct Pin {
        SourceMemory *pages_;
        uint64_t      ended_at_;
    };

    void end_locked(uint32_t buffer);
    void spare_locked();
    bool passed_locked(uint64_t moment) const;
    void keep_all_locked();
    void give_back_all_locked();

    PosixLock                 lock_;
    MonotonicClock            clock_;
    KeyedSlots<uint64_t, Pin> pins_;
    const GlBatchProgress    *members_[most_members];
    uint32_t                  count_;
    uint64_t                  ends_;
    uint32_t                  live_;
    uint32_t                  ending_;
    uint32_t                  kept_;
    bool                      room_;
};

}

#endif
