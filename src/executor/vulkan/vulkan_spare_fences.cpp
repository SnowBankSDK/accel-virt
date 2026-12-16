#include "executor/vulkan/vulkan_spare_fences.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

VulkanSpareFences::VulkanSpareFences() : spares_{}, count_(0u)
{
    AV_SCOPE("VulkanSpareFences::VulkanSpareFences");
}

bool VulkanSpareFences::keep(uint64_t device, uint64_t fence)
{
    AV_SCOPE("VulkanSpareFences::keep");
    if (device == 0u || fence == 0u || count_ == most || kept_of(device) == most_of_a_device) return false;
    spares_[count_++] = Spare{device, fence};
    return true;
}

uint64_t VulkanSpareFences::take(uint64_t device)
{
    AV_SCOPE("VulkanSpareFences::take");
    for (uint32_t at = count_; at != 0u; at--) {
        if (spares_[at - 1u].device_ != device) continue;
        const uint64_t fence = spares_[at - 1u].fence_;
        spares_[at - 1u] = spares_[--count_];
        spares_[count_] = Spare{};
        return fence;
    }
    return 0u;
}

uint32_t VulkanSpareFences::count() const
{
    AV_SCOPE("VulkanSpareFences::count");
    return count_;
}

uint32_t VulkanSpareFences::kept_of(uint64_t device) const
{
    AV_SCOPE("VulkanSpareFences::kept_of");
    uint32_t kept = 0u;
    for (uint32_t at = 0u; at < count_; at++)
        if (spares_[at].device_ == device) kept++;
    return kept;
}

bool VulkanSpareFences::invariants_hold() const
{
    AV_SCOPE("VulkanSpareFences::invariants_hold");
    if (count_ > most) return false;
    for (uint32_t at = 0u; at < most; at++) {
        const bool used = at < count_;
        if (used != (spares_[at].fence_ != 0u) || used != (spares_[at].device_ != 0u)) return false;
        if (used && kept_of(spares_[at].device_) > most_of_a_device) return false;
    }
    return true;
}

}
