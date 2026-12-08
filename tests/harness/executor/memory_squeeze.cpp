#include "harness/executor/memory_squeeze.hpp"

#include "executor/host_ram_ledger.hpp"
#include "executor/vram_ledger.hpp"

namespace av {

MemorySqueeze::MemorySqueeze(VramLedger &vram) : vram_(vram), host_(nullptr), kept_budget_(0u), squeezed_(0u)
{
    vram.learn(vram.total());
    squeezed_ = vram.free_bytes();
    vram.hold(squeezed_);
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
    vram_.give(squeezed_);
    vram_.learn(vram_.total());
}

}
