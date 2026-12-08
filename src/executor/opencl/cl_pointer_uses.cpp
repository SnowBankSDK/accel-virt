#include "executor/opencl/cl_pointer_uses.hpp"

#include "core/platform/poll_clock.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/opencl/cl_event_signals.hpp"
#include "executor/teardown_budget.hpp"

namespace av {

ClPointerUses::ClPointerUses(BlockSource &blocks, ClEventSignals &signals)
    : uses_(blocks, Pool::paged), tallies_(blocks, Pool::paged), joined_(blocks, Pool::paged), signals_(signals),
      staged_(0u), unsignalled_(0u)
{
    AV_SCOPE("ClPointerUses::ClPointerUses");
}

ClPointerUses::~ClPointerUses()
{
    AV_SCOPE("ClPointerUses::~ClPointerUses");
    release_all();
}

// Staged before the command is enqueued, so a use that cannot be kept, or a buffer that cannot be held, refuses the
// command rather than let it run unheld.
bool ClPointerUses::stage(uint64_t memory, cl_mem buffer)
{
    AV_SCOPE("ClPointerUses::stage");
    if (memory == 0u) return true;
    if (buffer != nullptr && ::clRetainMemObject(buffer) != CL_SUCCESS) return false;
    Tally   *tally = tallies_.find(memory);
    uint32_t slot = 0u;
    if (tally == nullptr && tallies_.insert(memory, Tally{0u, no_use, false}, slot) == Status::ok)
        tally = tallies_.at(slot);
    if (tally != nullptr && uses_.append(Use{memory, nullptr, buffer, tally->newest_, Wake::none}) == Status::ok) {
        tally->newest_ = uses_.size() - 1u;
        tally->uses_++;
        return true;
    }
    if (tally != nullptr && tally->uses_ == 0u) static_cast<void>(tallies_.erase(memory));
    if (buffer != nullptr) static_cast<void>(::clReleaseMemObject(buffer));
    return false;
}

bool ClPointerUses::staged() const
{
    AV_SCOPE("ClPointerUses::staged");
    return uses_.size() > staged_;
}

// A command that holds a buffer, or reaches memory already let go of, is watched as it is committed.
void ClPointerUses::commit(cl_event event)
{
    AV_SCOPE("ClPointerUses::commit");
    const uint32_t first = staged_;
    bool           awaited = false;
    bool           let_go = false;
    for (uint32_t index = first; index < uses_.size(); index++) {
        Use &use = uses_.at(index);
        if (event != nullptr && ::clRetainEvent(event) == CL_SUCCESS) use.event_ = event;
        const bool watched = tallies_.find(use.memory_)->watched_;
        awaited = awaited || use.buffer_ != nullptr || watched;
        let_go = let_go || watched;
    }
    staged_ = uses_.size();
    if (awaited) watch_command(first, let_go);
}

// The memory's owner let go of it while commands that reached it are still to run: each is flushed, so it runs without
// waiting for the guest, and signals the session once it has, as each later command that reaches the memory will.
void ClPointerUses::watch(uint64_t memory)
{
    AV_SCOPE("ClPointerUses::watch");
    Tally *const tally = tallies_.find(memory);
    if (tally == nullptr || tally->watched_) return;
    tally->watched_ = true;
    cl_event flushed = nullptr;
    for (uint32_t index = tally->newest_; index != no_use; index = uses_.at(index).older_) {
        if (index >= staged_ || uses_.at(index).event_ == flushed) continue;
        flushed = uses_.at(index).event_;
        watch_command(index, true);
    }
}

// The uses of one command sit side by side and share its event, which is watched once for all of them. A command whose
// event is not held is never taken to have run, so there is nothing to wait for.
void ClPointerUses::watch_command(uint32_t index, bool flush)
{
    AV_SCOPE("ClPointerUses::watch_command");
    const cl_event event = uses_.at(index).event_;
    if (event == nullptr) return;
    if (flush) flush_queue_of(event);
    if (uses_.at(index).wake_ != Wake::none) return;
    uint32_t first = index;
    while (first != 0u && uses_.at(first - 1u).event_ == event) first--;
    const bool signals = signals_.watch(event, CL_COMPLETE) == CL_SUCCESS;
    for (uint32_t at = first; at < staged_ && uses_.at(at).event_ == event; at++) uses_.at(at).wake_ = Wake::signals;
    if (signals) return;
    uses_.at(first).wake_ = Wake::polled;
    unsignalled_++;
}

void ClPointerUses::flush_queue_of(cl_event event) const
{
    AV_SCOPE("ClPointerUses::flush_queue_of");
    cl_command_queue queue = nullptr;
    if (::clGetEventInfo(event, CL_EVENT_COMMAND_QUEUE, sizeof queue, &queue, nullptr) == CL_SUCCESS && queue != nullptr)
        static_cast<void>(::clFlush(queue));
}

bool ClPointerUses::polled() const
{
    AV_SCOPE("ClPointerUses::polled");
    return unsignalled_ != 0u;
}

// The staged uses are the newest of their memory, so each is unchained from the front, newest first.
void ClPointerUses::abandon()
{
    AV_SCOPE("ClPointerUses::abandon");
    for (uint32_t index = uses_.size(); index > staged_; index--) {
        const Use   &use = uses_.at(index - 1u);
        Tally *const tally = tallies_.find(use.memory_);
        tally->newest_ = use.older_;
        if (--tally->uses_ == 0u) static_cast<void>(tallies_.erase(use.memory_));
        let_go(use);
    }
    uses_.truncate(staged_);
}

// A command that ended in an error has run as far as it will. An event that cannot be read is not taken to have run.
bool ClPointerUses::ran(const Use &use) const
{
    AV_SCOPE("ClPointerUses::ran");
    if (use.event_ == nullptr) return false;
    cl_int status = CL_QUEUED;
    return ::clGetEventInfo(use.event_, CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof status, &status, nullptr) ==
               CL_SUCCESS &&
           status <= CL_COMPLETE;
}

void ClPointerUses::let_go(const Use &use)
{
    AV_SCOPE("ClPointerUses::let_go");
    if (use.event_ != nullptr) static_cast<void>(::clReleaseEvent(use.event_));
    if (use.buffer_ != nullptr) static_cast<void>(::clReleaseMemObject(use.buffer_));
    if (use.wake_ == Wake::polled) unsignalled_--;
}

// What settle has not yet seen run: the driver is asked only there, once per command.
bool ClPointerUses::in_use(uint64_t memory) const
{
    AV_SCOPE("ClPointerUses::in_use");
    return tallies_.find(memory) != nullptr;
}

// The wait list of a command that ends `memory`: the guest's, then the event of every use of it still to run, oldest
// first. A use whose event is not held cannot be waited on, so the command is refused and the memory kept. The guest's
// list holds `count` events: the decoder refuses one whose count and pointer disagree before any handler sees it.
Status ClPointerUses::behind(uint64_t memory, cl_uint count, const cl_event *listed, cl_uint &joined_count,
                             const cl_event *&joined)
{
    AV_SCOPE("ClPointerUses::behind");
    joined_count = count;
    joined = listed;
    const Tally *const tally = tallies_.find(memory);
    if (tally == nullptr) return Status::ok;
    if (count > GrowableArray<cl_event>::most_values - tally->uses_) return Status::no_memory;
    const Status room = joined_.resize(count + tally->uses_, nullptr);
    if (room != Status::ok) return room;
    for (uint32_t at = 0u; at < count; at++) joined_.at(at) = listed[at];
    uint32_t at = count + tally->uses_;
    for (uint32_t index = tally->newest_; index != no_use; index = uses_.at(index).older_) {
        if (uses_.at(index).event_ == nullptr) return Status::invalid_state;
        joined_.at(--at) = uses_.at(index).event_;
    }
    joined_count = count + tally->uses_;
    joined = joined_.begin();
    return Status::ok;
}

// Forgets every use whose command has run, letting go of its event and its buffer, and chains what it keeps again at
// the places it moved to. The uses of one command share its event and sit side by side, so the driver is asked once
// for them.
void ClPointerUses::settle()
{
    AV_SCOPE("ClPointerUses::settle");
    const uint32_t staging = uses_.size() - staged_;
    tallies_.for_each([](uint64_t, Tally &tally) {
        tally.uses_ = 0u;
        tally.newest_ = no_use;
    });
    uint32_t kept = 0u;
    cl_event asked = nullptr;
    bool     answered = false;
    for (uint32_t index = 0u; index < uses_.size(); index++) {
        Use use = uses_.at(index);
        if (index < staged_ && use.event_ != nullptr && use.event_ != asked) {
            asked = use.event_;
            answered = ran(use);
        }
        if (index < staged_ && use.event_ != nullptr && answered) {
            let_go(use);
            continue;
        }
        retally(use, kept);
        uses_.at(kept++) = use;
    }
    uses_.truncate(kept);
    staged_ = kept - staging;
    tallies_.erase_if([](uint64_t, const Tally &tally) { return tally.uses_ == 0u; });
}

void ClPointerUses::retally(Use &use, uint32_t index)
{
    AV_SCOPE("ClPointerUses::retally");
    Tally *const tally = tallies_.find(use.memory_);
    use.older_ = tally->newest_;
    tally->newest_ = index;
    tally->uses_++;
}

bool ClPointerUses::drain(PollClock &clock, const TeardownBudget &budget)
{
    AV_SCOPE("ClPointerUses::drain");
    constexpr uint64_t poll_nanoseconds = 100000u;
    for (;;) {
        settle();
        if (uses_.size() == 0u) return true;
        if (budget.expired()) return false;
        clock.pause(poll_nanoseconds);
    }
}

void ClPointerUses::release_all()
{
    AV_SCOPE("ClPointerUses::release_all");
    for (const Use &use : uses_) let_go(use);
    uses_.clear();
    tallies_.clear();
    joined_.clear();
    staged_ = 0u;
    unsignalled_ = 0u;
}

uint32_t ClPointerUses::count() const
{
    AV_SCOPE("ClPointerUses::count");
    return uses_.size();
}

// A tally's chain runs through exactly its count of uses, every one of its memory.
bool ClPointerUses::chained(uint64_t memory, const Tally &tally) const
{
    AV_SCOPE("ClPointerUses::chained");
    uint32_t walked = 0u;
    for (uint32_t index = tally.newest_; index != no_use; index = uses_.at(index).older_) {
        if (walked == tally.uses_ || index >= uses_.size() || uses_.at(index).memory_ != memory) return false;
        walked++;
    }
    return walked == tally.uses_ && walked != 0u;
}

bool ClPointerUses::invariants_hold() const
{
    AV_SCOPE("ClPointerUses::invariants_hold");
    if (staged_ > uses_.size()) return false;
    uint32_t polling = 0u;
    for (uint32_t index = 0u; index < uses_.size(); index++) {
        const Use &use = uses_.at(index);
        if (use.memory_ == 0u || (index >= staged_ && (use.event_ != nullptr || use.wake_ != Wake::none))) return false;
        if (use.wake_ == Wake::polled) polling++;
    }
    if (polling != unsignalled_) return false;
    uint32_t tallied = 0u;
    bool     chains = true;
    tallies_.for_each([this, &tallied, &chains](uint64_t memory, const Tally &tally) {
        chains = chains && chained(memory, tally);
        tallied += tally.uses_;
    });
    return chains && tallied == uses_.size() && uses_.invariants_hold() && tallies_.invariants_hold() &&
           joined_.invariants_hold();
}

}
