#ifndef AV_RING_CONSUMER_HPP
#define AV_RING_CONSUMER_HPP

#include "core/support/status.hpp"
#include "device/context/batch_times.hpp"
#include "device/context/held_completions.hpp"
#include "device/context/ring_window.hpp"
#include "device/context/submission_watchdog.hpp"
#include "proto/submission/fault_code.hpp"
#include "proto/submission/ring_progress.hpp"

#include <stdint.h>

namespace av {

class D3dOrdering;

class BatchExecutor;
class FenceReporter;
class Host;
struct RingConsumerProbe;

class RingConsumer {
public:
    RingConsumer(Host &host, FenceReporter &fences, BatchExecutor &batches);
    RingConsumer(const RingConsumer &) = delete;
    RingConsumer &operator=(const RingConsumer &) = delete;

    [[nodiscard]] Status prepare(const RingWindow &ring);
    void                 withdraw();
    void                 attach();
    void                 detach();
    void                *leave_thread() const;
    void                 thread_joined(void *left) const;
    void                 wait_on(void *wake);
    void                 service();
    void                 abandon();

    bool     attached() const;
    bool     faulted() const;
    uint64_t head() const;
    uint64_t earliest_pending() const;
    uint64_t published_end() const;
    bool     consumed_to(uint64_t end) const;
    bool     has_work() const;
    uint64_t watchdog_deadline() const;
    void     announce_awake(bool awake);
    bool     poll();
    void     order_with(D3dOrdering &ordering);
    void     announce_to(D3dOrdering &ordering);
    uint64_t last_fence() const;
    uint64_t batches() const;
    const BatchTimes &times() const;

    bool invariants_hold() const;

private:
    void                 serve();
    [[nodiscard]] Status consume_next();
    void                 complete_or_hold(uint64_t fence);
    void                 await_progress();
    uint64_t             session_deadline();
    bool                 settle();
    void                 note_clock(uint64_t published_at);
    void                 note_work();
    void                 fault(FaultCode code, const char *reason, uint64_t value);

    Host          &host_;
    FenceReporter &fences_;
    BatchExecutor &executor_;
    RingWindow     ring_;
    RingProgress progress_;
    HeldCompletions held_;
    SubmissionWatchdog watchdog_;
    uint64_t     head_;
    uint64_t     running_end_;
    uint64_t     last_fence_;
    uint64_t     batches_;
    BatchTimes   times_;
    uint64_t     held_since_;
    D3dOrdering *ordering_;
    D3dOrdering *announced_;
    void        *wake_;
    bool         clock_pairs_;
    bool         prepared_;
    bool         attached_;
    bool         faulted_;
    bool         serving_;
    bool         publishing_;

    friend struct RingConsumerProbe;
};

}

#endif
