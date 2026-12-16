#pragma once

#include <cstdint>

namespace av {

// Fences guests destroyed, reset and kept for the next plain fence the same device creates: on some hosts' drivers
// making or destroying a fence is a kernel call of a fifth of a millisecond, and applications make one a frame.
class VulkanSpareFences {
public:
    static constexpr uint32_t most = 64u;
    static constexpr uint32_t most_of_a_device = 16u;

    VulkanSpareFences();
    VulkanSpareFences(const VulkanSpareFences &) = delete;
    VulkanSpareFences &operator=(const VulkanSpareFences &) = delete;

    bool     keep(uint64_t device, uint64_t fence);
    uint64_t take(uint64_t device);
    uint32_t count() const;
    bool     invariants_hold() const;

private:
    struct Spare {
        uint64_t device_;
        uint64_t fence_;
    };

    uint32_t kept_of(uint64_t device) const;

    Spare    spares_[most];
    uint32_t count_;
};

}
