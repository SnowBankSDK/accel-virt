#include "proto/vulkan/host_copy_images.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/generated/vulkan/vk_format_layout.h"

namespace av {

namespace {

constexpr VkImageUsageFlags host_transfer_usage = 0x00400000u;

uint64_t blocks_of(uint64_t texels, uint64_t block)
{
    AV_SCOPE("blocks_of");
    return (texels + block - 1u) / block;
}

uint64_t mip_size(uint32_t size, uint32_t mip)
{
    AV_SCOPE("mip_size");
    const uint64_t shrunk = mip < 32u ? uint64_t{size} >> mip : 0u;
    return shrunk != 0u ? shrunk : 1u;
}

bool span_fits(int32_t offset, uint32_t extent, uint64_t size)
{
    AV_SCOPE("span_fits");
    return offset >= 0 && extent != 0u && static_cast<uint64_t>(offset) + extent <= size;
}

}

HostCopyImages::HostCopyImages(BlockSource &blocks) : slots_(blocks, Pool::paged)
{
    AV_SCOPE("HostCopyImages::HostCopyImages");
}

bool HostCopyImages::record(uint64_t image, uint64_t device, const VkImageCreateInfo &create)
{
    AV_SCOPE("HostCopyImages::record");
    if (image == 0u) return false;
    if ((create.usage & host_transfer_usage) == 0u) return true;
    const Entry entry{device, create.format, create.imageType, create.extent, create.mipLevels, create.arrayLayers,
                      create.samples};
    Entry *const known = slots_.find(image);
    if (known != nullptr) {
        *known = entry;
        return true;
    }
    uint32_t slot = 0u;
    return slots_.insert(image, entry, slot) == Status::ok;
}

void HostCopyImages::forget(uint64_t image)
{
    AV_SCOPE("HostCopyImages::forget");
    static_cast<void>(slots_.erase(image));
}

void HostCopyImages::forget_device(uint64_t device)
{
    AV_SCOPE("HostCopyImages::forget_device");
    slots_.erase_if([device](uint64_t, Entry &entry) { return entry.device_ == device; });
}

bool HostCopyImages::layer_count(const Entry &entry, const VkImageSubresourceLayers &layers, uint64_t &count) const
{
    AV_SCOPE("HostCopyImages::layer_count");
    count = 0u;
    const VkImageAspectFlags aspect = layers.aspectMask;
    if (aspect != VK_IMAGE_ASPECT_COLOR_BIT && aspect != VK_IMAGE_ASPECT_DEPTH_BIT && aspect != VK_IMAGE_ASPECT_STENCIL_BIT)
        return false;
    vkproto::FormatLayout layout = {};
    if (!vkproto::format_layout(entry.format_, static_cast<VkImageAspectFlagBits>(aspect), layout)) return false;
    const uint64_t remaining = entry.array_layers_ > layers.baseArrayLayer ? entry.array_layers_ - layers.baseArrayLayer : 0u;
    count = layers.layerCount == VK_REMAINING_ARRAY_LAYERS ? remaining : layers.layerCount;
    return count != 0u && count <= remaining;
}

bool HostCopyImages::bytes(uint64_t image, const VkImageSubresourceLayers &layers, VkExtent3D extent,
                           uint32_t row_length, uint32_t image_height, uint64_t &out) const
{
    AV_SCOPE("HostCopyImages::bytes");
    out = 0u;
    const Entry *const entry = slots_.find(image);
    uint64_t           count = 0u;
    if (entry == nullptr || !layer_count(*entry, layers, count)) return false;
    vkproto::FormatLayout layout = {};
    if (!vkproto::format_layout(entry->format_, static_cast<VkImageAspectFlagBits>(layers.aspectMask), layout)) return false;
    if (extent.width == 0u || extent.height == 0u || extent.depth == 0u) return false;
    const uint64_t row = row_length != 0u ? row_length : extent.width;
    const uint64_t height = image_height != 0u ? image_height : extent.height;
    if (row < extent.width || height < extent.height) return false;
    const uint64_t row_stride = blocks_of(row, layout.block_width) * layout.block_bytes;
    const uint64_t last_row = blocks_of(extent.width, layout.block_width) * layout.block_bytes;
    uint64_t       slice_stride = 0u;
    uint64_t       slices = 0u;
    uint64_t       total = 0u;
    uint64_t       rows = 0u;
    if (__builtin_mul_overflow(count, uint64_t{extent.depth}, &slices) ||
        (slices > 1u && (__builtin_mul_overflow(row_stride, blocks_of(height, layout.block_height), &slice_stride) ||
                         __builtin_mul_overflow(slices - 1u, slice_stride, &total))) ||
        __builtin_mul_overflow(blocks_of(extent.height, layout.block_height) - 1u, row_stride, &rows) ||
        __builtin_add_overflow(total, rows, &total) || __builtin_add_overflow(total, last_row, &total) ||
        total > most_bytes)
        return false;
    out = total;
    return true;
}

bool HostCopyImages::region_fits(uint64_t image, const VkImageSubresourceLayers &layers, VkOffset3D offset,
                                 VkExtent3D extent) const
{
    AV_SCOPE("HostCopyImages::region_fits");
    const Entry *const entry = slots_.find(image);
    uint64_t           count = 0u;
    if (entry == nullptr || entry->samples_ != VK_SAMPLE_COUNT_1_BIT || layers.mipLevel >= entry->mip_levels_ ||
        !layer_count(*entry, layers, count))
        return false;
    if (entry->type_ == VK_IMAGE_TYPE_3D && (layers.baseArrayLayer != 0u || count != 1u)) return false;
    return span_fits(offset.x, extent.width, mip_size(entry->extent_.width, layers.mipLevel)) &&
           span_fits(offset.y, extent.height, mip_size(entry->extent_.height, layers.mipLevel)) &&
           span_fits(offset.z, extent.depth, mip_size(entry->extent_.depth, layers.mipLevel));
}

bool HostCopyImages::same_shape(uint64_t image, uint64_t other) const
{
    AV_SCOPE("HostCopyImages::same_shape");
    const Entry *const one = slots_.find(image);
    const Entry *const two = slots_.find(other);
    return one != nullptr && two != nullptr && one->format_ == two->format_ && one->type_ == two->type_ &&
           one->extent_.width == two->extent_.width && one->extent_.height == two->extent_.height &&
           one->extent_.depth == two->extent_.depth && one->mip_levels_ == two->mip_levels_ &&
           one->array_layers_ == two->array_layers_ && one->samples_ == two->samples_;
}

bool HostCopyImages::same_layers(uint64_t image, const VkImageSubresourceLayers &layers, uint64_t other,
                                 const VkImageSubresourceLayers &other_layers) const
{
    AV_SCOPE("HostCopyImages::same_layers");
    const Entry *const one = slots_.find(image);
    const Entry *const two = slots_.find(other);
    uint64_t           first = 0u;
    uint64_t           second = 0u;
    return one != nullptr && two != nullptr && layers.aspectMask == other_layers.aspectMask &&
           layer_count(*one, layers, first) && layer_count(*two, other_layers, second) && first == second;
}

uint32_t HostCopyImages::live() const
{
    AV_SCOPE("HostCopyImages::live");
    return slots_.count();
}

bool HostCopyImages::invariants_hold() const
{
    AV_SCOPE("HostCopyImages::invariants_hold");
    return slots_.invariants_hold();
}

}
