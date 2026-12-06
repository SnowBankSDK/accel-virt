#ifndef AV_MEMORY_SQUEEZE_HPP
#define AV_MEMORY_SQUEEZE_HPP

#include <cstdint>

namespace av {

class ByteLedger;
class HostRamLedger;

class MemorySqueeze {
public:
    static constexpr std::uint64_t host_budget = 4096u;

    explicit MemorySqueeze(ByteLedger &vram);
    MemorySqueeze(ByteLedger &vram, HostRamLedger &host);
    ~MemorySqueeze();
    MemorySqueeze(const MemorySqueeze &) = delete;
    MemorySqueeze &operator=(const MemorySqueeze &) = delete;

private:
    ByteLedger    &vram_;
    HostRamLedger *host_;
    std::uint64_t  kept_budget_;
    std::uint64_t  squeezed_;
    bool           taken_;
};

}

#endif
