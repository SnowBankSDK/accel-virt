#include "executor/opencl/cl_pointer_uses.hpp"

#include "core/platform/poll_clock.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/teardown_budget.hpp"

namespace av {

ClPointerUses::ClPointerUses(BlockSource &blocks)
    : uses_(blocks, Pool::paged), tallies_(blocks, Pool::paged), joined_(blocks, Pool::paged), staged_(0u)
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
    if (tally == nullptr && tallies_.insert(memory, Tally{0u, no_use}, slot) == Status::ok) tally = tallies_.at(slot);
    if (tally != nullptr && uses_.append(Use{memory, nullptr, buffer, tally->newest_}) == Status::ok) {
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

void ClPointerUses::commit(cl_event event)
{
    AV_SCOPE("ClPointerUses::commit");
    for (uint32_t index = staged_; index < uses_.size(); index++)
        if (event != nullptr && ::clRetainEvent(event) == CL_SUCCESS) uses_.at(index).event_ = event;
    staged_ = uses_.size();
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
    tallies_.for_each([](uint64_t, Tally &tally) { tally = Tally{0u, no_use}; });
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
    for (uint32_t index = 0u; index < uses_.size(); index++) {
        const Use &use = uses_.at(index);
        if (use.memory_ == 0u || (index >= staged_ && use.event_ != nullptr)) return false;
    }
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
