#ifndef AV_HOST_RAM_POLICY_HPP
#define AV_HOST_RAM_POLICY_HPP

#include <stdint.h>

namespace av {

class HostRamPolicy {
public:
    static constexpr uint64_t mebibyte = 1ull << 20;
    static constexpr uint64_t auto_floor = 4ull << 30;
    static constexpr uint64_t auto_divisor = 4u;
    static constexpr uint64_t least_reserve = 512ull << 20;
    // A host taken down to 1 GiB available had no free block of 8 kB left and its kernel killed QEMU for a 32 kB
    // allocation; taken down to 2.3 GiB by the same guest allocation it lost its large blocks for a second and went on.
    static constexpr uint64_t least_floor = 2ull << 30;
    static constexpr uint64_t floor_divisor = 16u;
    static constexpr uint64_t least_budget = 1ull << 30;

    HostRamPolicy();
    explicit HostRamPolicy(uint32_t reserve_mib);

    uint32_t reserve_mib() const;
    uint64_t reserve_for(uint64_t host_total) const;
    uint64_t floor_for(uint64_t host_total) const;
    uint64_t budget_for(uint64_t host_total, uint64_t guest_ram) const;

private:
    uint32_t reserve_mib_;
};

}

#endif
