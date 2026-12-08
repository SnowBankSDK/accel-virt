#ifndef AV_COMMAND_RANGES_HPP
#define AV_COMMAND_RANGES_HPP

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class ImageSubresources;
class VulkanAddresses;
class VulkanQueryPools;

// Whether the buffer ranges, image regions and query slots a recorded command or a view names lie inside the
// buffers, images and query pools it names. Drivers turn these straight into GPU addresses and table indices, so
// this is the one place a guest's offsets, extents and indices are held against the objects' real extents.
class CommandRanges {
public:
    CommandRanges(const VulkanAddresses &buffers, const ImageSubresources &images, const VulkanQueryPools &queries);
    CommandRanges(const CommandRanges &) = delete;
    CommandRanges &operator=(const CommandRanges &) = delete;

    bool range(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize bytes) const;
    bool records(VkBuffer buffer, VkDeviceSize offset, uint32_t count, uint32_t stride, uint64_t each) const;
    bool word(VkBuffer buffer, VkDeviceSize offset) const;
    bool indices(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize bytes) const;
    bool copies(VkBuffer from, VkBuffer to, uint32_t count, const VkBufferCopy *regions) const;
    bool copies(const VkCopyBufferInfo2 &copy) const;
    bool vertices(uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets, const VkDeviceSize *sizes) const;
    bool feedback(uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets, const VkDeviceSize *sizes) const;
    bool counters(uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets) const;
    bool described(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize bytes) const;
    bool writes(const VkWriteDescriptorSet &write) const;
    bool view(const VkBufferViewCreateInfo &create) const;

    bool view(const VkImageViewCreateInfo &create) const;
    bool ranges(VkImage image, uint32_t count, const VkImageSubresourceRange *ranges) const;
    bool copies(VkImage from, VkImage to, uint32_t count, const VkImageCopy *regions) const;
    bool copies(const VkCopyImageInfo2 &copy) const;
    bool loads(VkBuffer from, VkImage to, uint32_t count, const VkBufferImageCopy *regions) const;
    bool loads(const VkCopyBufferToImageInfo2 &copy) const;
    bool stores(VkImage from, VkBuffer to, uint32_t count, const VkBufferImageCopy *regions) const;
    bool stores(const VkCopyImageToBufferInfo2 &copy) const;
    bool blits(VkImage from, VkImage to, uint32_t count, const VkImageBlit *regions) const;
    bool blits(const VkBlitImageInfo2 &blit) const;
    bool resolves(VkImage from, VkImage to, uint32_t count, const VkImageResolve *regions) const;
    bool resolves(const VkResolveImageInfo2 &resolve) const;
    bool barriers(uint32_t buffer_count, const VkBufferMemoryBarrier *buffers, uint32_t image_count,
                  const VkImageMemoryBarrier *images) const;
    bool barriers(uint32_t count, const VkDependencyInfo *dependencies) const;
    bool transitions(uint32_t count, const VkHostImageLayoutTransitionInfo *transitions) const;

    bool queries(VkQueryPool pool, uint32_t first, uint32_t count) const;
    bool begins(VkQueryPool pool, uint32_t query, uint32_t views) const;
    bool stamps(VkQueryPool pool, uint32_t query, uint32_t views) const;
    bool results(VkQueryPool pool, uint32_t first, uint32_t count, VkBuffer buffer, VkDeviceSize offset,
                 VkDeviceSize stride, VkQueryResultFlags flags) const;
    bool describes(VkQueryPool pool, uint32_t first, uint32_t count, VkQueryType type) const;

private:
    bool copied(VkBuffer buffer, VkImage image, const VkBufferImageCopy2 &region) const;

    const VulkanAddresses   &buffers_;
    const ImageSubresources &images_;
    const VulkanQueryPools  &queries_;
};

}

#endif
