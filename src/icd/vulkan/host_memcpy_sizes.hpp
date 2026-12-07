#ifndef AV_ICD_HOST_MEMCPY_SIZES_HPP
#define AV_ICD_HOST_MEMCPY_SIZES_HPP

#include "core/support/keyed_slots.hpp"

#include <stdint.h>

#include <vulkan/vulkan_core.h>

namespace av {
class BlockSource;
}

namespace av::icd {

// The guest's memcpy layout of a host-transfer image is its tightly packed linear layout, since a copy flagged
// VK_HOST_IMAGE_COPY_MEMCPY_EXT is sent as a plain copy of the whole subresource; these are its sizes.
class HostMemcpySizes {
public:
    explicit HostMemcpySizes(BlockSource &blocks);
    HostMemcpySizes(const HostMemcpySizes &) = delete;
    HostMemcpySizes &operator=(const HostMemcpySizes &) = delete;

    [[nodiscard]] bool record(uint64_t image, uint64_t device, const VkImageCreateInfo &create);
    void               forget(uint64_t image);
    void               forget_device(uint64_t device);
    void               answer(uint64_t image, const VkImageSubresource &subresource, VkSubresourceLayout2 &layout) const;
    void               answer_for(const VkImageCreateInfo &create, const VkImageSubresource &subresource,
                                  VkSubresourceLayout2 &layout) const;
    uint32_t           live() const;
    bool               invariants_hold() const;

private:
    struct Entry {
        uint64_t   device_;
        VkFormat   format_;
        VkExtent3D extent_;
        uint32_t   mip_levels_;
    };

    [[nodiscard]] bool bytes(const Entry &entry, const VkImageSubresource &subresource, uint64_t &out) const;
    void               write(const Entry &entry, const VkImageSubresource &subresource,
                             VkSubresourceLayout2 &layout) const;

    KeyedSlots<uint64_t, Entry> slots_;
};

}

#endif
