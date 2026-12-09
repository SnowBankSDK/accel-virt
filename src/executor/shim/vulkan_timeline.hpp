#ifndef AV_VULKAN_TIMELINE_HPP
#define AV_VULKAN_TIMELINE_HPP

#include <stdint.h>
#include <vulkan/vulkan_core.h>

namespace av {

class SharedPayload;
class VulkanDeviceTable;

class VulkanTimeline {
public:
    VulkanTimeline();
    ~VulkanTimeline();
    VulkanTimeline(const VulkanTimeline &) = delete;
    VulkanTimeline &operator=(const VulkanTimeline &) = delete;

    [[nodiscard]] bool make(const VulkanDeviceTable &table);
    [[nodiscard]] bool make_exportable(const VulkanDeviceTable &table);
    [[nodiscard]] bool import_payload(const VulkanDeviceTable &table, const SharedPayload &payload);
    [[nodiscard]] bool export_payload(SharedPayload &payload) const;
    [[nodiscard]] bool wait(uint64_t value, uint64_t nanoseconds) const;
    void               release();

    bool        made() const;
    VkSemaphore semaphore() const;

private:
    [[nodiscard]] bool create(const VulkanDeviceTable &table, const void *chain);

    const VulkanDeviceTable *table_;
    VkSemaphore              semaphore_;
};

}

#endif
