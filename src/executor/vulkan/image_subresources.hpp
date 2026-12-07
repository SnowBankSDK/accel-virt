#ifndef AV_IMAGE_SUBRESOURCES_HPP
#define AV_IMAGE_SUBRESOURCES_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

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
    uint32_t             count() const;
    bool                 invariants_hold() const;

private:
    struct Shape {
        bool holds(const VkImageSubresource &subresource) const;

        uint64_t device_;
        uint32_t mips_;
        uint32_t layers_;
        uint32_t planes_;
    };

    KeyedSlots<uint64_t, Shape> images_;
};

}

#endif
