#include "executor/vulkan/vulkan_sparse_resources.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

VulkanSparseResources::VulkanSparseResources(BlockSource &blocks) : resources_(blocks, Pool::paged)
{
    AV_SCOPE("VulkanSparseResources::VulkanSparseResources");
}

Status VulkanSparseResources::note_buffer(uint64_t buffer, uint64_t device, const VkBufferCreateInfo &create)
{
    AV_SCOPE("VulkanSparseResources::note_buffer");
    if ((create.flags & VK_BUFFER_CREATE_SPARSE_BINDING_BIT) == 0u) return Status::ok;
    if (buffer == 0u) return Status::invalid_parameter;
    forget(buffer);
    uint32_t slot = 0u;
    return resources_.insert(buffer, Resource{device, false, false, VkExtent3D{}, 0u, 0u}, slot);
}

Status VulkanSparseResources::note_image(uint64_t image, uint64_t device, const VkImageCreateInfo &create)
{
    AV_SCOPE("VulkanSparseResources::note_image");
    if ((create.flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT) == 0u) return Status::ok;
    if (image == 0u || create.mipLevels == 0u || create.arrayLayers == 0u) return Status::invalid_parameter;
    forget(image);
    const bool resident = (create.flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT) != 0u;
    uint32_t   slot = 0u;
    return resources_.insert(image, Resource{device, true, resident, create.extent, create.mipLevels, create.arrayLayers},
                             slot);
}

void VulkanSparseResources::forget(uint64_t resource)
{
    AV_SCOPE("VulkanSparseResources::forget");
    static_cast<void>(resources_.erase(resource));
}

void VulkanSparseResources::forget_device(uint64_t device)
{
    AV_SCOPE("VulkanSparseResources::forget_device");
    resources_.erase_if([device](uint64_t, Resource &resource) { return resource.device_ == device; });
}

void VulkanSparseResources::clear()
{
    AV_SCOPE("VulkanSparseResources::clear");
    resources_.clear();
}

const VulkanSparseResources::Resource *VulkanSparseResources::find(uint64_t device, uint64_t resource, bool image) const
{
    AV_SCOPE("VulkanSparseResources::find");
    const Resource *const found = resources_.find(resource);
    return found != nullptr && found->device_ == device && found->image_ == image ? found : nullptr;
}

bool VulkanSparseResources::buffer(uint64_t device, uint64_t buffer) const
{
    AV_SCOPE("VulkanSparseResources::buffer");
    return find(device, buffer, false) != nullptr;
}

bool VulkanSparseResources::image(uint64_t device, uint64_t image) const
{
    AV_SCOPE("VulkanSparseResources::image");
    return find(device, image, true) != nullptr;
}

// A bind lies inside the resource's memory requirements and starts on a sparse block; a buffer's bind also ends on
// one. Binds of an image's metadata are refused: the host would have to know where the metadata's mip tail lies.
bool VulkanSparseResources::opaque_fits(const VkSparseMemoryBind &bind, const VkMemoryRequirements &needs,
                                        bool buffer) const
{
    AV_SCOPE("VulkanSparseResources::opaque_fits");
    const uint64_t block = needs.alignment != 0u ? needs.alignment : 1u;
    if (bind.flags != 0u || bind.size == 0u || bind.resourceOffset >= needs.size ||
        bind.size > needs.size - bind.resourceOffset || bind.resourceOffset % block != 0u)
        return false;
    if (bind.memory != VK_NULL_HANDLE && bind.memoryOffset % block != 0u) return false;
    return !buffer || bind.size % block == 0u;
}

bool VulkanSparseResources::axis_fits(int32_t offset, uint32_t size, uint32_t whole, uint32_t granularity,
                                      uint64_t &blocks) const
{
    AV_SCOPE("VulkanSparseResources::axis_fits");
    if (granularity == 0u || offset < 0 || size == 0u) return false;
    const uint32_t start = static_cast<uint32_t>(offset);
    if (start % granularity != 0u || start > whole || size > whole - start) return false;
    if (size % granularity != 0u && start + size != whole) return false;
    blocks = (uint64_t{size} + granularity - 1u) / granularity;
    return true;
}

// An image bind names one subresource below the mip tail of an aspect the driver reported, starts on a sparse block
// and ends on one or at the subresource's edge; bytes is the memory it takes, one block size per sparse block.
bool VulkanSparseResources::blocks_fit(uint64_t device, uint64_t image, const VkSparseImageMemoryBind &bind,
                                       const VkSparseImageMemoryRequirements *requirements, uint32_t count,
                                       uint64_t block, uint64_t &bytes) const
{
    AV_SCOPE("VulkanSparseResources::blocks_fit");
    bytes = 0u;
    const Resource *const shape = find(device, image, true);
    if (shape == nullptr || !shape->resident_ || bind.flags != 0u || block == 0u) return false;
    const VkImageSubresource              &named = bind.subresource;
    const VkSparseImageMemoryRequirements *aspect = nullptr;
    for (uint32_t at = 0u; at < count && aspect == nullptr; at++) {
        const VkImageAspectFlags reported = requirements[at].formatProperties.aspectMask;
        if (named.aspectMask != 0u && (reported & VK_IMAGE_ASPECT_METADATA_BIT) == 0u &&
            (named.aspectMask & ~reported) == 0u)
            aspect = &requirements[at];
    }
    if (aspect == nullptr || named.mipLevel >= shape->mip_levels_ || named.mipLevel >= aspect->imageMipTailFirstLod ||
        named.arrayLayer >= shape->array_layers_ || named.mipLevel >= 32u)
        return false;
    const VkExtent3D &whole = shape->extent_;
    const VkExtent3D &granularity = aspect->formatProperties.imageGranularity;
    const uint32_t    width = whole.width >> named.mipLevel;
    const uint32_t    height = whole.height >> named.mipLevel;
    const uint32_t    depth = whole.depth >> named.mipLevel;
    uint64_t          wide = 0u;
    uint64_t          high = 0u;
    uint64_t          deep = 0u;
    if (!axis_fits(bind.offset.x, bind.extent.width, width != 0u ? width : 1u, granularity.width, wide) ||
        !axis_fits(bind.offset.y, bind.extent.height, height != 0u ? height : 1u, granularity.height, high) ||
        !axis_fits(bind.offset.z, bind.extent.depth, depth != 0u ? depth : 1u, granularity.depth, deep))
        return false;
    if (bind.memory != VK_NULL_HANDLE && bind.memoryOffset % block != 0u) return false;
    uint64_t blocks = 0u;
    return !__builtin_mul_overflow(wide, high, &blocks) && !__builtin_mul_overflow(blocks, deep, &blocks) &&
           !__builtin_mul_overflow(blocks, block, &bytes);
}

uint32_t VulkanSparseResources::count() const
{
    AV_SCOPE("VulkanSparseResources::count");
    return resources_.count();
}

bool VulkanSparseResources::invariants_hold() const
{
    AV_SCOPE("VulkanSparseResources::invariants_hold");
    bool sound = resources_.invariants_hold();
    resources_.for_each([&sound](uint64_t resource, const Resource &held) {
        sound = sound && resource != 0u && (held.image_ || !held.resident_) &&
                (!held.image_ || (held.mip_levels_ != 0u && held.array_layers_ != 0u));
    });
    return sound;
}

}
