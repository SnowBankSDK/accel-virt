#include "harness/executor/memory_squeeze.hpp"

#include "executor/host_ram_ledger.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/framework/test_registry.hpp"

namespace av {

// The squeeze takes room nothing allocates, which a driver goes on counting free: a ledger that went on following the
// driver's budget would admit it again at its next reading, at once where the budget follows the host's free RAM
// (lavapipe). The ledger stops following for as long as the squeeze lasts.
MemorySqueeze::MemorySqueeze(VramLedger &vram)
    : vram_(vram), host_(nullptr), followed_(vram.follow(nullptr)), kept_budget_(0u), squeezed_(0u), taken_(false)
{
    // A ledger that shares the host's RAM reads the host's free memory again before a take, so the room it admitted a
    // moment ago can shrink by then: take what it admits after that reading.
    constexpr std::uint32_t most_attempts = 4u;
    for (std::uint32_t attempt = 0u; attempt < most_attempts && !taken_; attempt++) {
        squeezed_ = vram.admissible();
        taken_ = vram.take(squeezed_);
    }
    CHECK(taken_);
}

MemorySqueeze::MemorySqueeze(VramLedger &vram, HostRamLedger &host) : MemorySqueeze(vram)
{
    host_ = &host;
    kept_budget_ = host.budget();
    host.budget(host_budget);
}

MemorySqueeze::~MemorySqueeze()
{
    if (host_ != nullptr) host_->budget(kept_budget_);
    if (taken_) vram_.give(squeezed_);
    static_cast<void>(vram_.follow(followed_));
}

}
