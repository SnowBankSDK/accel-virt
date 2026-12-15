#include "miniport/scheduling/execution_node.hpp"

#include "miniport/driver/interrupt_notification.hpp"
#include "core/platform/spin_lock_guard.hpp"
#include "core/platform/invariant_scope.hpp"
#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"
#include "core/platform/spin_lock_try_guard.hpp"

namespace av {

ExecutionNode::ExecutionNode(Platform &platform, uint32_t ordinal)
    : platform_(platform), ordinal_(ordinal), lock_(platform, LockRank::execution_node), pending_{}, head_(0u), count_(0u),
      last_submitted_(0u), last_completed_(0u), preemption_fence_(0u), preemption_requested_(false),
      stopped_(false), progress_time_(0u), owners_{}, awaited_{}, queued_at_{}, preempted_(0u), ready_at_{},
      completed_(0u), answer_time_(0u), answer_worst_(0u), answer_slow_(0u), answer_slower_(0u), held_(0u), held_time_(0u), held_worst_(0u)
      {
          AV_SCOPE("ExecutionNode::ExecutionNode");
      }

Status ExecutionNode::submit(uint32_t fence)
{
    AV_SCOPE("ExecutionNode::submit");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::submit");
    return queue(fence, nullptr, 0u);
}

Status ExecutionNode::submit(uint32_t fence, void *owner, uint64_t awaited)
{
    AV_SCOPE("ExecutionNode::submit");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::submit");
    return owner == nullptr ? Status::invalid_parameter : queue(fence, awaited != 0u ? owner : nullptr, awaited);
}

Status ExecutionNode::queue(uint32_t fence, void *owner, uint64_t awaited)
{
    AV_SCOPE("ExecutionNode::queue");
    SpinLockGuard lock(lock_);
    InvariantScope<ExecutionNode> guard(platform_, *this, "submit");
    if (stopped_) return Status::invalid_state;
    // SubmissionFenceId is 32 bits and wraps, so fences are ordered by their signed distance.
    if (static_cast<int32_t>(fence - last_submitted_) <= 0 || count_ == capacity) return Status::invalid_parameter;
    const uint64_t now = platform_.interrupt_time();
    if (count_ == 0u) progress_time_ = now;
    const uint32_t tail = (head_ + count_) % capacity;
    pending_[tail] = fence;
    owners_[tail] = owner;
    awaited_[tail] = awaited;
    queued_at_[tail] = now;
    ready_at_[tail] = awaited != 0u ? 0u : now;
    count_++;
    last_submitted_ = fence;
    return Status::ok;
}

void ExecutionNode::finish(const void *owner, uint64_t completed)
{
    AV_SCOPE("ExecutionNode::finish");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::finish");
    SpinLockGuard lock(lock_);
    InvariantScope<ExecutionNode> guard(platform_, *this, "finish");
    if (owner == nullptr) return;
    for (uint32_t index = 0u; index < count_; index++) {
        const uint32_t slot = (head_ + index) % capacity;
        if (owners_[slot] != owner || awaited_[slot] == 0u || awaited_[slot] > completed) continue;
        awaited_[slot] = 0u;
        ready_at_[slot] = platform_.interrupt_time();
    }
}

uint32_t ExecutionNode::release_overdue(uint64_t now, void **owners, uint32_t room, uint32_t *named)
{
    AV_SCOPE("ExecutionNode::release_overdue");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::release_overdue");
    SpinLockGuard lock(lock_);
    InvariantScope<ExecutionNode> guard(platform_, *this, "release_overdue");
    uint32_t released = 0u;
    uint32_t listed = 0u;
    for (uint32_t index = 0u; index < count_; index++) {
        const uint32_t slot = (head_ + index) % capacity;
        if (awaited_[slot] == 0u || now < queued_at_[slot] + overdue_after) continue;
        awaited_[slot] = 0u;
        ready_at_[slot] = now;
        released++;
        bool listed_already = false;
        for (uint32_t earlier = 0u; earlier < listed; earlier++) listed_already = listed_already || owners[earlier] == owners_[slot];
        if (owners != nullptr && listed < room && !listed_already) owners[listed++] = owners_[slot];
    }
    if (named != nullptr) *named = listed;
    return released;
}

Status ExecutionNode::preempt(uint32_t fence)
{
    AV_SCOPE("ExecutionNode::preempt");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::preempt");
    SpinLockGuard lock(lock_);
    preemption_fence_ = fence;
    preemption_requested_ = true;
    return Status::ok;
}

bool ExecutionNode::take(uint32_t &fence)
{
    AV_SCOPE("ExecutionNode::take");
    SpinLockGuard lock(lock_);
    InvariantScope<ExecutionNode> guard(platform_, *this, "take");
    if (count_ == 0u || awaited_[head_] != 0u) return false;
    fence = pending_[head_];
    progress_time_ = platform_.interrupt_time();
    // A packet completes in the order it was submitted, so one the host has answered waits for every earlier one.
    // How long the host took and how long the order then held the packet are what a late flip is made of.
    constexpr uint64_t a_millisecond = 10000u;
    const uint64_t     ready = ready_at_[head_];
    const uint64_t     answer = ready > queued_at_[head_] ? ready - queued_at_[head_] : 0u;
    const uint64_t     held = progress_time_ > ready ? progress_time_ - ready : 0u;
    completed_++;
    answer_time_ += answer;
    held_time_ += held;
    if (answer > answer_worst_) answer_worst_ = answer;
    if (answer > 2u * a_millisecond) answer_slow_++;
    if (answer > 4u * a_millisecond) answer_slower_++;
    if (held > held_worst_) held_worst_ = held;
    if (held > a_millisecond) held_++;
    head_ = (head_ + 1u) % capacity;
    count_--;
    last_completed_ = fence;
    return true;
}

bool ExecutionNode::take_preemption(uint32_t &fence, uint32_t &last_completed, uint32_t &returned)
{
    AV_SCOPE("ExecutionNode::take_preemption");
    SpinLockGuard lock(lock_);
    InvariantScope<ExecutionNode> guard(platform_, *this, "take_preemption");
    if (!preemption_requested_) return false;
    preemption_requested_ = false;
    returned = count_;
    preempted_ += count_;
    head_ = 0u;
    count_ = 0u;
    last_submitted_ = last_completed_;
    progress_time_ = platform_.interrupt_time();
    fence = preemption_fence_;
    last_completed = last_completed_;
    return true;
}

Status ExecutionNode::complete(InterruptNotification &notification, uint32_t *returned)
{
    AV_SCOPE("ExecutionNode::complete");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::complete");
    uint32_t fence = 0u;
    while (take(fence)) {
        const Status status = notification.report_completed(fence, ordinal_);
        if (status != Status::ok) return status;
    }
    uint32_t last_completed = 0u;
    uint32_t taken_back = 0u;
    if (!take_preemption(fence, last_completed, taken_back)) return Status::ok;
    if (returned != nullptr) *returned = taken_back;
    return notification.report_preempted(fence, last_completed, ordinal_);
}

uint32_t ExecutionNode::current_fence()
{
    AV_SCOPE("ExecutionNode::current_fence");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::current_fence");
    SpinLockGuard lock(lock_);
    return last_completed_;
}

uint32_t ExecutionNode::last_submitted()
{
    AV_SCOPE("ExecutionNode::last_submitted");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::last_submitted");
    SpinLockGuard lock(lock_);
    return last_submitted_;
}

uint64_t ExecutionNode::progress_time()
{
    AV_SCOPE("ExecutionNode::progress_time");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::progress_time");
    SpinLockGuard lock(lock_);
    return progress_time_;
}

void ExecutionNode::reset()
{
    AV_SCOPE("ExecutionNode::reset");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::reset");
    SpinLockGuard lock(lock_);
    InvariantScope<ExecutionNode> guard(platform_, *this, "reset");
    head_ = 0u;
    count_ = 0u;
    preemption_requested_ = false;
    stopped_ = true;
}

void ExecutionNode::restart()
{
    AV_SCOPE("ExecutionNode::restart");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::restart");
    SpinLockGuard lock(lock_);
    InvariantScope<ExecutionNode> guard(platform_, *this, "restart");
    stopped_ = false;
}

uint32_t ExecutionNode::abort_pending()
{
    AV_SCOPE("ExecutionNode::abort_pending");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::abort_pending");
    SpinLockGuard lock(lock_);
    InvariantScope<ExecutionNode> guard(platform_, *this, "abort_pending");
    const uint32_t executing = count_ != 0u ? pending_[head_] : last_completed_;
    head_ = 0u;
    count_ = 0u;
    preemption_requested_ = false;
    return executing;
}

uint32_t ExecutionNode::pending()
{
    AV_SCOPE("ExecutionNode::pending");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::pending");
    SpinLockGuard lock(lock_);
    return count_;
}

uint64_t ExecutionNode::completed()
{
    AV_SCOPE("ExecutionNode::completed");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::completed");
    SpinLockGuard lock(lock_);
    return completed_;
}

void ExecutionNode::report(StateWriter &writer)
{
    AV_SCOPE("ExecutionNode::report");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNode::report");
    const SpinLockTryGuard guard(lock_);
    writer.open("execution_node", ordinal_);
    writer.flag("busy", !guard.held());
    if (guard.held()) {
        writer.number("pending", count_);
        writer.number("last_submitted", last_submitted_);
        writer.number("last_completed", last_completed_);
        writer.flag("preemption_requested", preemption_requested_);
        writer.number("preemption_fence", preemption_fence_);
        writer.flag("stopped", stopped_);
        writer.number("progress_time", progress_time_);
        writer.number("preempted", preempted_);
        writer.number("completed", completed_);
        writer.number("answer_time", answer_time_);
        writer.number("answer_worst", answer_worst_);
        writer.number("answer_over_two_milliseconds", answer_slow_);
        writer.number("answer_over_four_milliseconds", answer_slower_);
        writer.number("held_over_a_millisecond", held_);
        writer.number("held_time", held_time_);
        writer.number("held_worst", held_worst_);
        for (uint32_t index = 0u; index < count_; index++) {
            const uint32_t slot = (head_ + index) % capacity;
            writer.open("packet", index);
            writer.number("fence", pending_[slot]);
            writer.address("owner", owners_[slot]);
            writer.number("awaited", awaited_[slot]);
            writer.close();
        }
    }
    writer.close();
}

bool ExecutionNode::invariants_hold() const
{
    AV_SCOPE("ExecutionNode::invariants_hold");
    if (count_ > capacity || static_cast<int32_t>(last_completed_ - last_submitted_) > 0 || (stopped_ && count_ != 0u))
        return false;
    uint32_t previous = last_completed_;
    for (uint32_t index = 0u; index < count_; index++) {
        const uint32_t slot = (head_ + index) % capacity;
        const uint32_t fence = pending_[slot];
        if (static_cast<int32_t>(fence - previous) <= 0 || (awaited_[slot] != 0u && owners_[slot] == nullptr))
            return false;
        previous = fence;
    }
    return count_ == 0u || previous == last_submitted_;
}

}
