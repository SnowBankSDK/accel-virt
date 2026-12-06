#include "harness/executor/memory_squeeze.hpp"

#include "executor/byte_ledger.hpp"
#include "executor/host_ram_ledger.hpp"
#include "harness/framework/test_registry.hpp"

namespace av {

MemorySqueeze::MemorySqueeze(ByteLedger &vram)
    : vram_(vram), host_(nullptr), kept_budget_(0u), squeezed_(vram.free_bytes()), taken_(vram.take(squeezed_))
{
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
