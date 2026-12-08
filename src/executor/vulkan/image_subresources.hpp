#ifndef AV_IMAGE_SUBRESOURCES_HPP
#define AV_IMAGE_SUBRESOURCES_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"
#include "proto/generated/vulkan/vk_format_layout.h"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

// Each image's levels, layers, aspects and texel extents. Drivers index their per-level and per-plane tables and
// address the image's memory from the subresources, ranges and regions a command names without checking them, so a
// command reaches the driver only when what it names lies inside its image.
class ImageSubresources {
public:
    explicit ImageSubresources(BlockSource &blocks);
    ImageSubresources(const ImageSubresources &) = delete;
    ImageSubresources &operator=(const ImageSubresources &) = delete;

    [[nodiscard]] Status take(uint64_t image, uint64_t device, const VkImageCreateInfo &create);
    void                 forget(uint64_t image);
    void                 forget_device(uint64_t device);
    bool                 admits(uint64_t image, const VkImageSubresource &subresource) const;
    bool                 admits(const VkImageCreateInfo &create, const VkImageSubresource &subresource) const;
    bool                 admits(uint64_t image, const VkImageSubresourceRange &range) const;
    bool                 views(const VkImageViewCreateInfo &create) const;
    bool                 region_fits(uint64_t image, const VkImageSubresourceLayers &layers, VkOffset3D offset,
                                     VkExtent3D extent) const;
    bool                 buffer_bytes(uint64_t image, const VkImageSubresourceLayers &layers, VkExtent3D extent,
                                      uint32_t row_length, uint32_t image_height, uint64_t &bytes) const;
    bool                 copy_fits(uint64_t source, uint64_t target, const VkImageCopy2 &region) const;
    bool                 resolve_fits(uint64_t source, uint64_t target, const VkImageResolve2 &region) const;
    bool                 blit_fits(uint64_t source, uint64_t target, const VkImageBlit2 &region) const;
    uint32_t             count() const;
    bool                 invariants_hold() const;

private:
    struct Shape {
        void                  take(uint64_t device, const VkImageCreateInfo &create);
        bool                  holds(const VkImageSubresource &subresource) const;
        bool                  holds(const VkImageSubresourceRange &range) const;
        bool                  viewed(const VkImageViewCreateInfo &create) const;
        bool                  flattened(const VkImageViewCreateInfo &create) const;
        bool                  sliced(const VkImageViewCreateInfo &create) const;
        bool                  aspects_held(VkImageAspectFlags aspects, bool copied) const;
        bool                  layers_held(const VkImageSubresourceLayers &layers, uint32_t &count) const;
        bool                  copied(const VkImageSubresourceLayers &layers, uint32_t &count) const;
        vkproto::FormatLayout block(VkImageAspectFlags aspect) const;
        VkExtent3D            extent_of(uint32_t mip, VkImageAspectFlags aspect) const;
        bool                  box_fits(const VkImageSubresourceLayers &layers, VkOffset3D offset, VkExtent3D elements) const;
        bool                  corners_fit(const VkImageSubresourceLayers &layers, const VkOffset3D *corners) const;
        bool                  copies_to(const Shape &target, const VkImageSubresourceLayers &from, VkOffset3D from_offset,
                                        const VkImageSubresourceLayers &to, VkOffset3D to_offset, VkExtent3D extent) const;
        bool                  blits_to(const Shape &target, const VkImageBlit2 &region) const;
        bool                  sound() const;

        uint64_t              device_;
        VkFormat              format_;
        VkImageType           type_;
        VkExtent3D            extent_;
        uint32_t              mips_;
        uint32_t              layers_;
        uint32_t              planes_;
        VkImageAspectFlags    aspects_;
        VkSampleCountFlagBits samples_;
        VkImageCreateFlags    flags_;
    };

    KeyedSlots<uint64_t, Shape> images_;
};

}

#endif
