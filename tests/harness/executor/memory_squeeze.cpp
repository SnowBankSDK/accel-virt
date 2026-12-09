#include "harness/executor/memory_squeeze.hpp"

#include "executor/byte_ledger.hpp"
#include "executor/host_ram_ledger.hpp"
#include "harness/framework/test_registry.hpp"

namespace av {

MemorySqueeze::MemorySqueeze(ByteLedger &vram) : vram_(vram), host_(nullptr), kept_budget_(0u), squeezed_(0u), taken_(false)
{
    // A ledger that follows the driver's budget reads it again before a take, so the room it admitted a moment ago
    // can shrink by then: take what it admits after that reading.
    constexpr std::uint32_t most_attempts = 4u;
    for (std::uint32_t attempt = 0u; attempt < most_attempts && !taken_; attempt++) {
        squeezed_ = vram.admissible();
        taken_ = vram.take(squeezed_);
    }
    CHECK(taken_);
}

MemorySqueeze::MemorySqueeze(ByteLedger &vram, HostRamLedger &host) : MemorySqueeze(vram)
{
    host_ = &host;
    kept_budget_ = host.budget();
    host.budget(host_budget);
}

MemorySqueeze::~MemorySqueeze()
{
    if (host_ != nullptr) host_->budget(kept_budget_);
    if (taken_) vram_.give(squeezed_);
}

}
