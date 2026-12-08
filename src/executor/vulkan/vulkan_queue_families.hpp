#ifndef AV_VULKAN_QUEUE_FAMILIES_HPP
#define AV_VULKAN_QUEUE_FAMILIES_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan_core.h>

#include <stdint.h>

namespace av {

class BlockSource;

// What each physical device offers, which queues each device was created with, and the family every queue and
// command pool belongs to. The host driver indexes fixed per-family tables with any family index it is handed and
// builds a command buffer for its pool's family only, so a family index reaches it once admitted here.
class VulkanQueueFamilies {
public:
    static constexpr uint32_t most_families = 64u;

    explicit VulkanQueueFamilies(BlockSource &blocks);
    VulkanQueueFamilies(const VulkanQueueFamilies &) = delete;
    VulkanQueueFamilies &operator=(const VulkanQueueFamilies &) = delete;

    [[nodiscard]] Status learn(uint64_t physical, const VkQueueFamilyProperties *offered, uint32_t count);
    bool                 admits(uint64_t physical, const VkDeviceCreateInfo &create) const;
    [[nodiscard]] Status open(uint64_t device, uint64_t physical, const VkDeviceCreateInfo &create);
    void                 close(uint64_t device);
    bool                 holds_family(uint64_t device, uint32_t family) const;
    bool                 admits_queue(uint64_t device, uint32_t family, uint32_t index,
                                      VkDeviceQueueCreateFlags flags) const;
    [[nodiscard]] Status queue_made(uint64_t queue, uint64_t device, uint32_t family);
    [[nodiscard]] Status record(uint64_t pool, uint64_t device, uint32_t family);
    void                 forget(uint64_t pool);
    bool                 runs_on(uint64_t pool, uint64_t queue) const;
    bool                 same_family(uint64_t pool, uint64_t other) const;
    bool                 shares(uint64_t device, VkSharingMode sharing, uint32_t count, const uint32_t *families) const;
    bool                 shares_on(uint64_t physical, VkSharingMode sharing, uint32_t count,
                                   const uint32_t *families) const;
    bool                 orders(uint64_t device, uint32_t buffer_count, const VkBufferMemoryBarrier *buffers,
                                uint32_t image_count, const VkImageMemoryBarrier *images) const;
    bool                 orders(uint64_t device, const VkDependencyInfo &dependency) const;
    void                 clear();
    uint32_t             flags_of(uint64_t pool) const;
    uint32_t             count() const;

    bool invariants_hold() const;

private:
    struct Offered {
        bool offers(const VkDeviceQueueCreateInfo &queues) const;
        bool names(uint32_t family) const;
        bool shares(VkSharingMode sharing, uint32_t count, const uint32_t *families) const;

        uint32_t count_;
        uint32_t flags_[most_families];
        uint32_t queues_[most_families];
    };

    struct Created {
        uint64_t physical_;
        uint32_t plain_[most_families];
        uint32_t protected_[most_families];
    };

    struct Member {
        bool shares_family(const Member &other) const;

        uint64_t device_;
        uint32_t family_;
        uint32_t flags_;
    };

    const Offered *offered_to(uint64_t device) const;

    KeyedSlots<uint64_t, Offered> physicals_;
    KeyedSlots<uint64_t, Created> devices_;
    KeyedSlots<uint64_t, Member>  queues_;
    KeyedSlots<uint64_t, Member>  pools_;
};

}

#endif
