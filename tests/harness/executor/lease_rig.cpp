#include "harness/executor/lease_rig.hpp"

#include "executor/vram_ledger.hpp"

namespace av {

// The filler takes room nothing allocates, which a driver goes on counting free, so the ledger stops following the
// driver's budget for the rig's life: the room it leaves is the room the lease gets, wherever the budget moves. It
// takes what the ledger admits beyond that room, which where the GPU shares the host's RAM the host's ledger bounds too.
LeaseRig::LeaseRig(VramLedger *vram, ByteLedger *host, std::uint64_t room, const std::uint64_t *initial)
    : vram_(vram), followed_(vram != nullptr ? vram->follow(nullptr) : nullptr), lease_(), transport_(lease_), guest_(),
      filler_()
{
    filler_.bind(vram);
    if (vram != nullptr && vram->cap() != UINT64_MAX) {
        const std::uint64_t admissible = vram->admissible();
        if (admissible > room) static_cast<void>(filler_.take_session(admissible - room));
    }
    lease_.bind(vram, host);
    lease_.open(initial);
    guest_.reset(initial);
}

LeaseRig::~LeaseRig()
{
    static_cast<void>(lease_.close());
    static_cast<void>(filler_.close());
    if (vram_ != nullptr) static_cast<void>(vram_->follow(followed_));
}

SessionLease &LeaseRig::host() { return lease_; }
MemoryLease  &LeaseRig::guest() { return guest_; }

bool LeaseRig::admit(std::uint64_t bytes) { return guest_.take(transport_, LeaseRecord::Kind::device, bytes); }

void LeaseRig::credit(std::uint64_t bytes) { guest_.give(transport_, LeaseRecord::Kind::device, bytes); }

std::uint64_t LeaseRig::in_use() const
{
    if (vram_ == nullptr) return 0u;
    const std::uint64_t used = vram_->used();
    const std::uint64_t held = lease_.idle(LeaseRecord::Kind::device) + filler_.held();
    return used > held ? used - held : 0u;
}

std::uint64_t LeaseRig::room() const { return vram_ != nullptr ? vram_->free_bytes() : 0u; }

}
