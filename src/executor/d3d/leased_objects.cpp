#include "executor/d3d/leased_objects.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/session_lease.hpp"

namespace av {

LeasedObjects::LeasedObjects(BlockSource &blocks) : LeasedObjects(blocks, LeaseRecord::Kind::device)
{
    AV_SCOPE("LeasedObjects::LeasedObjects");
}

LeasedObjects::LeasedObjects(BlockSource &blocks, LeaseRecord::Kind kind)
    : charges_(blocks, Pool::paged), lease_(nullptr), kind_(kind), drawn_(0u), owed_(0u), pending_(0u)
{
    AV_SCOPE("LeasedObjects::LeasedObjects");
}

void LeasedObjects::draw_from(SessionLease *lease)
{
    AV_SCOPE("LeasedObjects::draw_from");
    settle();
    charges_.clear();
    lease_ = lease;
}

// The lease's idle bytes pass to the ledger before the host makes the object: the host's own allocation takes them
// there without being judged again, since a lease the session was granted is memory it was promised. settle() takes
// back whatever no kept object was assigned.
void LeasedObjects::charge(uint64_t bytes)
{
    AV_SCOPE("LeasedObjects::charge");
    if (lease_ == nullptr || bytes == 0u || charges_.reserve(charges_.count() + 1u) != Status::ok) return;
    drawn_ += lease_->of(kind_).lend(UINT64_MAX);
    pending_ += bytes;
}

void LeasedObjects::assign(uint32_t id)
{
    AV_SCOPE("LeasedObjects::assign");
    if (pending_ == 0u) return;
    const uint64_t bytes = covered(pending_);
    pending_ = 0u;
    uint64_t stale = 0u;
    if (charges_.take(id, stale)) restore(stale);
    uint32_t slot = 0u;
    if (bytes == 0u || charges_.insert(id, bytes, slot) != Status::ok) return;
    owed_ += bytes;
}

void LeasedObjects::recharge(uint32_t id, uint64_t bytes)
{
    AV_SCOPE("LeasedObjects::recharge");
    const uint64_t wanted = pending_;
    pending_ = 0u;
    uint64_t *const held = charges_.find(id);
    const uint64_t  before = held != nullptr ? *held : 0u;
    if (bytes <= before) {
        restore(before - bytes);
        if (bytes == 0u) static_cast<void>(charges_.erase(id));
        else *held = bytes;
        return;
    }
    const uint64_t more = covered(bytes - before < wanted ? bytes - before : wanted);
    uint32_t       slot = 0u;
    if (more == 0u) return;
    if (held != nullptr) *held += more;
    else if (charges_.insert(id, more, slot) != Status::ok) return;
    owed_ += more;
}

void LeasedObjects::settle()
{
    AV_SCOPE("LeasedObjects::settle");
    if (lease_ != nullptr) lease_->of(kind_).recall(drawn_);
    restore(drawn_ - owed_);
    drawn_ = 0u;
    owed_ = 0u;
    pending_ = 0u;
}

void LeasedObjects::release(uint32_t id)
{
    AV_SCOPE("LeasedObjects::release");
    uint64_t bytes = 0u;
    if (charges_.take(id, bytes)) restore(bytes);
}

uint64_t LeasedObjects::charged(uint32_t id) const
{
    AV_SCOPE("LeasedObjects::charged");
    const uint64_t *const bytes = charges_.find(id);
    return bytes != nullptr ? *bytes : 0u;
}

uint32_t LeasedObjects::count() const
{
    AV_SCOPE("LeasedObjects::count");
    return charges_.count();
}

uint64_t LeasedObjects::covered(uint64_t wanted) const
{
    AV_SCOPE("LeasedObjects::covered");
    const uint64_t unassigned = drawn_ - owed_;
    return wanted < unassigned ? wanted : unassigned;
}

void LeasedObjects::restore(uint64_t bytes)
{
    AV_SCOPE("LeasedObjects::restore");
    if (lease_ != nullptr && bytes != 0u) lease_->of(kind_).restore(bytes);
}

bool LeasedObjects::invariants_hold() const
{
    AV_SCOPE("LeasedObjects::invariants_hold");
    return owed_ <= drawn_ && (lease_ != nullptr || (drawn_ == 0u && pending_ == 0u)) && charges_.invariants_hold();
}

}
