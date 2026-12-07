#ifndef AV_VULKAN_TIMELINE_WAITS_HPP
#define AV_VULKAN_TIMELINE_WAITS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

// The guest's timeline semaphores and the highest value a submission of the guest waits on each, so a device
// destroyed with its queues stalled on values nobody signals can be let go of: the host signals those values.
class VulkanTimelineWaits {
public:
    explicit VulkanTimelineWaits(BlockSource &blocks);
    VulkanTimelineWaits(const VulkanTimelineWaits &) = delete;
    VulkanTimelineWaits &operator=(const VulkanTimelineWaits &) = delete;

    [[nodiscard]] Status made(uint64_t device, uint64_t semaphore, const void *chain);
    void                 waited(const VkSubmitInfo *submits, uint32_t count);
    void                 waited(const VkSubmitInfo2 *submits, uint32_t count);
    void                 waited(const VkBindSparseInfo *binds, uint32_t count);
    bool                 awaited(uint64_t device) const;
    uint32_t             release(VkDevice device);
    void                 forget(uint64_t semaphore);
    void                 forget_device(uint64_t device);
    void                 clear();
    uint32_t             count() const;

    bool invariants_hold() const;

private:
    struct Line {
        uint64_t device_;
        uint64_t waited_;
    };

    void raise(uint64_t semaphore, uint64_t value);
    // VkSubmitInfo and VkBindSparseInfo carry their wait values the same way, in a chained VkTimelineSemaphoreSubmitInfo.
    template <typename Info> void waited_on_chained_values(const Info *infos, uint32_t count);

    KeyedSlots<uint64_t, Line> lines_;
};

}

#endif
