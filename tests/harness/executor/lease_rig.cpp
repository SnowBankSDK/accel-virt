#include "harness/executor/lease_rig.hpp"

#include "executor/vram_ledger.hpp"

namespace av {

LeaseRig::LeaseRig(VramLedger *vram, ByteLedger *host, std::uint64_t room, const std::uint64_t *initial)
    : vram_(vram), lease_(), transport_(lease_), guest_(), filled_(0u)
{
    if (vram != nullptr && vram->cap() != UINT64_MAX) {
        vram->learn(vram->total());
        const std::uint64_t free = vram->free_bytes();
        if (free > room) filled_ = free - room;
        vram->hold(filled_);
    }
    lease_.bind(vram, host);
    lease_.open(initial);
    guest_.reset(initial);
}

LeaseRig::~LeaseRig()
{
    static_cast<void>(lease_.close());
    if (vram_ == nullptr) return;
    vram_->give(filled_);
    vram_->learn(vram_->total());
}

SessionLease &LeaseRig::host() { return lease_; }
MemoryLease  &LeaseRig::guest() { return guest_; }

bool LeaseRig::admit(std::uint64_t bytes) { return guest_.take(transport_, LeaseRecord::Kind::device, bytes); }

void LeaseRig::credit(std::uint64_t bytes) { guest_.give(transport_, LeaseRecord::Kind::device, bytes); }

std::uint64_t LeaseRig::in_use() const
{
    if (vram_ == nullptr) return 0u;
    const std::uint64_t used = vram_->used();
    const std::uint64_t held = lease_.idle(LeaseRecord::Kind::device) + filled_;
    return used > held ? used - held : 0u;
}

std::uint64_t LeaseRig::room() const { return vram_ != nullptr ? vram_->free_bytes() : 0u; }

}
