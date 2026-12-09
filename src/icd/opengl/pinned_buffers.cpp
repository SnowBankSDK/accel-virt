#include "icd/opengl/pinned_buffers.hpp"

#include "core/platform/thread_lock_hold.hpp"
#include "core/trace/function_scope.hpp"
#include "guest/transport/host_allocation.hpp"
#include "icd/common/host_channel.hpp"
#include "icd/opengl/slice_groups.hpp"
#include "proto/resources/host_memory_request.hpp"

namespace av::glicd {

PinnedBuffers::PinnedBuffers(icd::HostChannel &channel, SliceGroups &groups, uint32_t group)
    : channel_(channel), groups_(groups), group_(group), bound_(0u)
{
    AV_SCOPE("PinnedBuffers::PinnedBuffers");
}

void PinnedBuffers::bind(uint32_t buffer)
{
    AV_SCOPE("PinnedBuffers::bind");
    bound_ = buffer;
}

uint32_t PinnedBuffers::bound() const
{
    AV_SCOPE("PinnedBuffers::bound");
    return bound_;
}

// The pages under a pin, lent to the host for the bound buffer's store and filed with the share group, whose buffer it
// is: whichever context lets go of the buffer, or the refusal of its store, gives them back.
Status PinnedBuffers::lend(const void *address, uint64_t bytes, HostAllocation *&lent, uint64_t &offset)
{
    AV_SCOPE("PinnedBuffers::lend");
    lent = nullptr;
    offset = 0u;
    if (bound_ == 0u) return Status::invalid_state;
    if (pinned(bound_)) return Status::conflict;
    const uintptr_t at = reinterpret_cast<uintptr_t>(address);
    const uintptr_t first = at & ~uintptr_t{page_bytes - 1u};
    const uintptr_t end = (at + bytes + page_bytes - 1u) & ~uintptr_t{page_bytes - 1u};
    HostAllocation *adopted = nullptr;
    const Status    lent_status =
        channel_.adopt_memory(reinterpret_cast<void *>(first), end - first,
                              HostMemoryRequest(HostMemoryRequest::Kind::readback, 0u), this, adopted);
    if (lent_status != Status::ok) return lent_status;
    const Status kept = keep(bound_, *adopted);
    if (kept != Status::ok) {
        static_cast<void>(channel_.close_memory(*adopted));
        return kept;
    }
    lent = adopted;
    offset = at - first;
    return Status::ok;
}

bool PinnedBuffers::pinned(uint32_t buffer) const
{
    AV_SCOPE("PinnedBuffers::pinned");
    const ThreadLockHold hold(groups_.lock());
    return groups_.pinned(group_, buffer);
}

Status PinnedBuffers::keep(uint32_t buffer, HostAllocation &lent)
{
    AV_SCOPE("PinnedBuffers::keep");
    const ThreadLockHold hold(groups_.lock());
    return groups_.insert_pin(group_, buffer, SliceGroups::Pin{this, &lent});
}

// A store the GL refused has no effect (GL 4.6 2.3.1) and a deleted buffer holds none: the pages go back once the host
// is done, through the channel that lent them. The group's lock is held through the retirement, so the context that
// lent them, which lets go of its pins under that lock (release), outlives the call.
void PinnedBuffers::give_back(uint32_t buffer)
{
    AV_SCOPE("PinnedBuffers::give_back");
    const ThreadLockHold hold(groups_.lock());
    SliceGroups::Pin     pin = {nullptr, nullptr};
    if (groups_.take_pin(group_, buffer, pin)) pin.owner_->retire(*pin.lent_);
}

void PinnedBuffers::retire(HostAllocation &lent)
{
    AV_SCOPE("PinnedBuffers::retire");
    channel_.retire_memory(lent);
}

void PinnedBuffers::forget(int32_t count, const uint32_t *buffers)
{
    AV_SCOPE("PinnedBuffers::forget");
    for (int32_t index = 0; buffers != nullptr && index < count; index++) {
        give_back(buffers[index]);
        if (buffers[index] == bound_) bound_ = 0u;
    }
}

void PinnedBuffers::reclaim()
{
    AV_SCOPE("PinnedBuffers::reclaim");
    channel_.reclaim_retired();
}

uint32_t PinnedBuffers::held() const
{
    AV_SCOPE("PinnedBuffers::held");
    const ThreadLockHold hold(groups_.lock());
    return groups_.pins_of(this);
}

void PinnedBuffers::release()
{
    AV_SCOPE("PinnedBuffers::release");
    const ThreadLockHold hold(groups_.lock());
    groups_.drop_pins(this);
}

}
