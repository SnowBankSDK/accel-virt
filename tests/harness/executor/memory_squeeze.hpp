#ifndef AV_MEMORY_SQUEEZE_HPP
#define AV_MEMORY_SQUEEZE_HPP

#include <cstdint>

namespace av {

class HostRamLedger;
class VramBudgetSource;
class VramLedger;

class MemorySqueeze {
public:
    static constexpr std::uint64_t host_budget = 4096u;

    explicit MemorySqueeze(VramLedger &vram);
    MemorySqueeze(VramLedger &vram, HostRamLedger &host);
    ~MemorySqueeze();
    MemorySqueeze(const MemorySqueeze &) = delete;
    MemorySqueeze &operator=(const MemorySqueeze &) = delete;

private:
    VramLedger       &vram_;
    HostRamLedger    *host_;
    VramBudgetSource *followed_;
    std::uint64_t     kept_budget_;
    std::uint64_t     squeezed_;
    std::uint64_t     held_;
    bool              taken_;
};

}

#endif
