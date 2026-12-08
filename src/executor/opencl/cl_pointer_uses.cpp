#include "executor/opencl/cl_pointer_uses.hpp"

#include "core/platform/poll_clock.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/teardown_budget.hpp"

namespace av {

ClPointerUses::ClPointerUses(BlockSource &blocks) : uses_(blocks, Pool::paged), joined_(blocks, Pool::paged), staged_(0u)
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
    if (uses_.append(Use{memory, nullptr, buffer}) == Status::ok) return true;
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

void ClPointerUses::abandon()
{
    AV_SCOPE("ClPointerUses::abandon");
    for (uint32_t index = staged_; index < uses_.size(); index++) let_go(uses_.at(index));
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
    for (const Use &use : uses_)
        if (use.memory_ == memory) return true;
    return false;
}

// The wait list of a command that ends `memory`: the guest's, then the event of every use of it still to run. A use
// whose event is not held cannot be waited on, so the command is refused and the memory kept. A list whose count and
// events disagree goes on as it is, for the driver to refuse.
Status ClPointerUses::behind(uint64_t memory, cl_uint count, const cl_event *listed, cl_uint &joined_count,
                             const cl_event *&joined)
{
    AV_SCOPE("ClPointerUses::behind");
    joined_count = count;
    joined = listed;
    if ((listed == nullptr) != (count == 0u)) return Status::ok;
    uint32_t reached = 0u;
    for (const Use &use : uses_) reached += use.memory_ == memory ? 1u : 0u;
    if (reached == 0u) return Status::ok;
    if (count > GrowableArray<cl_event>::most_values - reached) return Status::no_memory;
    const Status room = joined_.resize(count + reached, nullptr);
    if (room != Status::ok) return room;
    uint32_t at = 0u;
    for (; at < count; at++) joined_.at(at) = listed[at];
    for (const Use &use : uses_) {
        if (use.memory_ != memory) continue;
        if (use.event_ == nullptr) return Status::invalid_state;
        joined_.at(at++) = use.event_;
    }
    joined_count = at;
    joined = joined_.begin();
    return Status::ok;
}

// Forgets every use whose command has run, letting go of its event and its buffer. The uses of one command share its
// event and sit side by side, so the driver is asked once for them.
void ClPointerUses::settle()
{
    AV_SCOPE("ClPointerUses::settle");
    const uint32_t staging = uses_.size() - staged_;
    uint32_t       kept = 0u;
    cl_event       asked = nullptr;
    bool           answered = false;
    for (uint32_t index = 0u; index < uses_.size(); index++) {
        const Use use = uses_.at(index);
        if (index < staged_ && use.event_ != nullptr && use.event_ != asked) {
            asked = use.event_;
            answered = ran(use);
        }
        if (index < staged_ && use.event_ != nullptr && answered) {
            let_go(use);
            continue;
        }
        uses_.at(kept++) = use;
    }
    uses_.truncate(kept);
    staged_ = kept - staging;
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
    joined_.clear();
    staged_ = 0u;
}

uint32_t ClPointerUses::count() const
{
    AV_SCOPE("ClPointerUses::count");
    return uses_.size();
}

bool ClPointerUses::invariants_hold() const
{
    AV_SCOPE("ClPointerUses::invariants_hold");
    if (staged_ > uses_.size()) return false;
    for (uint32_t index = 0u; index < uses_.size(); index++) {
        const Use &use = uses_.at(index);
        if (use.memory_ == 0u || (index >= staged_ && use.event_ != nullptr)) return false;
    }
    return uses_.invariants_hold() && joined_.invariants_hold();
}

}
