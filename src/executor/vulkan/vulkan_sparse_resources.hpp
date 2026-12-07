#ifndef AV_VULKAN_SPARSE_RESOURCES_HPP
#define AV_VULKAN_SPARSE_RESOURCES_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

// The buffers and images made for sparse binding, and what a sparse bind into each must stay inside: an opaque range
// inside the resource's memory requirements, and an image's resident blocks inside one of its own subresources.
class VulkanSparseResources {
public:
    explicit VulkanSparseResources(BlockSource &blocks);
    VulkanSparseResources(const VulkanSparseResources &) = delete;
    VulkanSparseResources &operator=(const VulkanSparseResources &) = delete;

    [[nodiscard]] Status note_buffer(uint64_t buffer, uint64_t device, const VkBufferCreateInfo &create);
    [[nodiscard]] Status note_image(uint64_t image, uint64_t device, const VkImageCreateInfo &create);
    void                 forget(uint64_t resource);
    void                 forget_device(uint64_t device);
    void                 clear();

    bool buffer(uint64_t device, uint64_t buffer) const;
    bool image(uint64_t device, uint64_t image) const;
    bool opaque_fits(const VkSparseMemoryBind &bind, const VkMemoryRequirements &needs, bool buffer) const;
    bool blocks_fit(uint64_t device, uint64_t image, const VkSparseImageMemoryBind &bind,
                    const VkSparseImageMemoryRequirements *requirements, uint32_t count, uint64_t block,
                    uint64_t &bytes) const;

    uint32_t count() const;
    bool     invariants_hold() const;

private:
    struct Resource {
        uint64_t   device_;
        bool       image_;
        bool       resident_;
        VkExtent3D extent_;
        uint32_t   mip_levels_;
        uint32_t   array_layers_;
    };

    const Resource *find(uint64_t device, uint64_t resource, bool image) const;
    bool            axis_fits(int32_t offset, uint32_t size, uint32_t whole, uint32_t granularity,
                              uint64_t &blocks) const;

    KeyedSlots<uint64_t, Resource> resources_;
};

}

#endif
