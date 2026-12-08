#ifndef AV_CL_POINTER_USES_HPP
#define AV_CL_POINTER_USES_HPP

#include "core/support/growable_array.hpp"
#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <CL/cl.h>

#include <stdint.h>

namespace av {

class BlockSource;
class ClEventSignals;
class PollClock;
class TeardownBudget;

struct ClPointerUsesProbe;

// The enqueued commands that reach host memory by a raw pointer - an SVM block, or a mapping of a buffer - each with
// the memory it reached, from its enqueue until the driver has run it. A driver ties no lifetime to such a pointer:
// clSVMFree does not wait for the commands that use the block, an unmap may run ahead of a command of another queue
// that copies through the mapping, the last release of a buffer takes its mappings with it under such a command, and
// the commands of a queue the guest released keep running. So a use holds what it reached: a block is freed only once
// its uses have run, an unmap waits for the uses of its mapping, and a use of a mapping holds a reference on the
// buffer. A use whose event could not be held is never taken to have run, so what it reached is kept, and its session
// never drains. Each memory keeps a count of its uses and a chain through them, newest first, so whether memory is in
// use, and what a command that ends it waits for, costs its own uses and not every command still to run.
// What is waited for while the guest sends nothing - a buffer a use holds, memory its owner let go of - is watched: the
// command signals the session once it has run (a CL_COMPLETE callback through ClEventSignals), so the session is polled
// only for a command no callback could be set on, and a command that reached memory let go of is flushed, so it runs
// without waiting for the guest.
class ClPointerUses {
public:
    ClPointerUses(BlockSource &blocks, ClEventSignals &signals);
    ~ClPointerUses();
    ClPointerUses(const ClPointerUses &) = delete;
    ClPointerUses &operator=(const ClPointerUses &) = delete;

    [[nodiscard]] bool stage(uint64_t memory, cl_mem buffer);
    bool               staged() const;
    void               commit(cl_event event);
    void               abandon();

    bool                 in_use(uint64_t memory) const;
    void                 watch(uint64_t memory);
    bool                 polled() const;
    [[nodiscard]] Status behind(uint64_t memory, cl_uint count, const cl_event *listed, cl_uint &joined_count,
                                const cl_event *&joined);
    void                 settle();
    [[nodiscard]] bool   drain(PollClock &clock, const TeardownBudget &budget);
    void                 release_all();

    uint32_t count() const;
    bool     invariants_hold() const;

private:
    friend struct ClPointerUsesProbe;

    static constexpr uint32_t no_use = 0xFFFFFFFFu;

    // How the session learns that a use's command has run: not yet asked, a callback, or polling because no callback
    // could be set (counted once per command, on its first use).
    enum class Wake : uint8_t { none, signals, polled };

    struct Use {
        uint64_t memory_;
        cl_event event_;
        cl_mem   buffer_;
        uint32_t older_;
        Wake     wake_;
    };

    struct Tally {
        uint32_t uses_;
        uint32_t newest_;
        bool     watched_;
    };

    bool ran(const Use &use) const;
    void let_go(const Use &use);
    void retally(Use &use, uint32_t index);
    void watch_command(uint32_t index, bool flush);
    void flush_queue_of(cl_event event) const;
    bool chained(uint64_t memory, const Tally &tally) const;

    GrowableArray<Use>          uses_;
    KeyedSlots<uint64_t, Tally> tallies_;
    GrowableArray<cl_event>     joined_;
    ClEventSignals             &signals_;
    uint32_t                    staged_;
    uint32_t                    unsignalled_;
};

}

#endif
