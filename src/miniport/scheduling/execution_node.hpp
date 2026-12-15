#ifndef AV_EXECUTION_NODE_HPP
#define AV_EXECUTION_NODE_HPP

#include "core/platform/platform.hpp"
#include "core/platform/spin_lock.hpp"
#include "core/support/status.hpp"

#include <stdint.h>

namespace av {

class StateWriter;

class InterruptNotification;
struct ExecutionNodeProbe;

class ExecutionNode {
public:
    static constexpr uint32_t capacity = 64u;

    ExecutionNode(Platform &platform, uint32_t ordinal);
    ExecutionNode(const ExecutionNode &) = delete;
    ExecutionNode &operator=(const ExecutionNode &) = delete;

    [[nodiscard]] Status submit(uint32_t fence);
    [[nodiscard]] Status submit(uint32_t fence, void *owner, uint64_t awaited);
    void                 finish(const void *owner, uint64_t completed);
    static constexpr uint64_t overdue_after = 12000000u;
    uint32_t             release_overdue(uint64_t now, void **owners = nullptr, uint32_t room = 0u,
                                         uint32_t *named = nullptr);
    [[nodiscard]] Status preempt(uint32_t fence);
    [[nodiscard]] Status complete(InterruptNotification &notification, uint32_t *returned = nullptr);
    uint32_t             current_fence();
    uint32_t             pending();
    uint64_t             completed();
    uint32_t             last_submitted();
    uint64_t             progress_time();
    void                 reset();
    void                 restart();
    uint32_t             abort_pending();

    void report(StateWriter &writer);

    bool invariants_hold() const;

private:
    [[nodiscard]] Status queue(uint32_t fence, void *owner, uint64_t awaited);
    bool take(uint32_t &fence);
    bool take_preemption(uint32_t &fence, uint32_t &last_completed, uint32_t &returned);

    Platform &platform_;
    uint32_t  ordinal_;
    SpinLock  lock_;
    uint32_t  pending_[capacity];
    uint32_t  head_;
    uint32_t  count_;
    uint32_t  last_submitted_;
    uint32_t  last_completed_;
    uint32_t  preemption_fence_;
    bool      preemption_requested_;
    bool      stopped_;
    uint64_t  progress_time_;
    void     *owners_[capacity];
    uint64_t  awaited_[capacity];
    uint64_t  queued_at_[capacity];
    uint64_t  preempted_;
    uint64_t  ready_at_[capacity];
    uint64_t  completed_;
    uint64_t  answer_time_;
    uint64_t  answer_worst_;
    uint64_t  answer_slow_;
    uint64_t  answer_slower_;
    uint64_t  held_;
    uint64_t  held_time_;
    uint64_t  held_worst_;

    friend struct ExecutionNodeProbe;
};

}

#endif
