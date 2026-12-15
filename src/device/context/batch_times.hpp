#ifndef AV_BATCH_TIMES_HPP
#define AV_BATCH_TIMES_HPP

#include <stdint.h>

namespace av {

class StateWriter;

// Where the time of a context's batches goes on the host: waiting for its turn among the Direct3D rings, running, and
// waiting for the GPU to reach what it submitted. A guest frame is late when these add up to more than a refresh.
class BatchTimes {
public:
    enum class Phase : uint32_t { ordering, running, gpu, count };

    BatchTimes();

    void took(Phase phase, uint64_t nanoseconds);
    void took(Phase phase, uint64_t nanoseconds, uint64_t ended_at, uint64_t size);
    void report(StateWriter &writer) const;

private:
    static constexpr uint32_t phases = static_cast<uint32_t>(Phase::count);
    static constexpr uint64_t a_millisecond = 1000000u;

    uint64_t timed_[phases];
    uint64_t total_[phases];
    uint64_t worst_[phases];
    uint64_t over_one_[phases];
    uint64_t over_three_[phases];
    // The latest phases that ran over three milliseconds: when each ended, which it was, how long it took and how
    // many bytes the batch had. Their spacing tells a periodic stall from scattered ones.
    static constexpr uint32_t kept = 48u;
    uint64_t slow_ended_[kept];
    uint64_t slow_took_[kept];
    uint64_t slow_size_[kept];
    uint32_t slow_phase_[kept];
    uint64_t slow_count_;
};

}

#endif
