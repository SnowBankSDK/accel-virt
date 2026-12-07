#include "icd/vulkan/host_memcpy_sizes.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/generated/vulkan/vk_format_layout.h"

namespace av::icd {

namespace {

constexpr uint32_t longest_chain = 32u;

uint64_t blocks_of(uint32_t texels, uint32_t mip, uint32_t block)
{
    AV_SCOPE("blocks_of");
    const uint64_t level = texels >> mip > 0u ? texels >> mip : 1u;
    return (level + block - 1u) / block;
}

}

HostMemcpySizes::HostMemcpySizes(BlockSource &blocks) : slots_(blocks, Pool::paged)
{
    AV_SCOPE("HostMemcpySizes::HostMemcpySizes");
}

bool HostMemcpySizes::record(uint64_t image, uint64_t device, const VkImageCreateInfo &create)
{
    AV_SCOPE("HostMemcpySizes::record");
    if (image == 0u) return false;
    if ((create.usage & VK_IMAGE_USAGE_HOST_TRANSFER_BIT) == 0u) return true;
    const Entry entry{device, create.format, create.extent, create.mipLevels};
    Entry *const known = slots_.find(image);
    if (known != nullptr) {
        *known = entry;
        return true;
    }
    uint32_t slot = 0u;
    return slots_.insert(image, entry, slot) == Status::ok;
}

void HostMemcpySizes::forget(uint64_t image)
{
    AV_SCOPE("HostMemcpySizes::forget");
    static_cast<void>(slots_.erase(image));
}

void HostMemcpySizes::forget_device(uint64_t device)
{
    AV_SCOPE("HostMemcpySizes::forget_device");
    slots_.erase_if([device](uint64_t, Entry &entry) { return entry.device_ == device; });
}

// An image this driver does not know, or one made without host transfer, keeps the host's answer.
void HostMemcpySizes::answer(uint64_t image, const VkImageSubresource &subresource, VkSubresourceLayout2 &layout) const
{
    AV_SCOPE("HostMemcpySizes::answer");
    const Entry *const entry = slots_.find(image);
    if (entry != nullptr) write(*entry, subresource, layout);
}

void HostMemcpySizes::answer_for(const VkImageCreateInfo &create, const VkImageSubresource &subresource,
                                 VkSubresourceLayout2 &layout) const
{
    AV_SCOPE("HostMemcpySizes::answer_for");
    if ((create.usage & VK_IMAGE_USAGE_HOST_TRANSFER_BIT) == 0u) return;
    write(Entry{0u, create.format, create.extent, create.mipLevels}, subresource, layout);
}

void HostMemcpySizes::write(const Entry &entry, const VkImageSubresource &subresource,
                            VkSubresourceLayout2 &layout) const
{
    AV_SCOPE("HostMemcpySizes::write");
    uint64_t size = 0u;
    if (!bytes(entry, subresource, size)) return;
    auto *next = static_cast<VkBaseOutStructure *>(layout.pNext);
    for (uint32_t walked = 0u; next != nullptr && walked < longest_chain; walked++, next = next->pNext) {
        if (next->sType != VK_STRUCTURE_TYPE_SUBRESOURCE_HOST_MEMCPY_SIZE) continue;
        reinterpret_cast<VkSubresourceHostMemcpySize *>(next)->size = size;
        return;
    }
}

bool HostMemcpySizes::bytes(const Entry &entry, const VkImageSubresource &subresource, uint64_t &out) const
{
    AV_SCOPE("HostMemcpySizes::bytes");
    const VkImageAspectFlags aspect = subresource.aspectMask;
    if (aspect != VK_IMAGE_ASPECT_COLOR_BIT && aspect != VK_IMAGE_ASPECT_DEPTH_BIT && aspect != VK_IMAGE_ASPECT_STENCIL_BIT)
        return false;
    if (subresource.mipLevel >= entry.mip_levels_ || subresource.mipLevel >= 32u) return false;
    vkproto::FormatLayout layout = {};
    if (!vkproto::format_layout(entry.format_, static_cast<VkImageAspectFlagBits>(aspect), layout)) return false;
    const uint32_t mip = subresource.mipLevel;
    const uint64_t row = blocks_of(entry.extent_.width, mip, layout.block_width) * layout.block_bytes;
    const uint64_t rows = blocks_of(entry.extent_.height, mip, layout.block_height);
    const uint64_t depth = blocks_of(entry.extent_.depth, mip, 1u);
    uint64_t       slice = 0u;
    return !__builtin_mul_overflow(row, rows, &slice) && !__builtin_mul_overflow(slice, depth, &out);
}

uint32_t HostMemcpySizes::live() const
{
    AV_SCOPE("HostMemcpySizes::live");
    return slots_.count();
}

bool HostMemcpySizes::invariants_hold() const
{
    AV_SCOPE("HostMemcpySizes::invariants_hold");
    return slots_.invariants_hold();
}

}
