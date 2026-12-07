#include "executor/vulkan/vulkan_backend.hpp"

#include "core/log/driver_log.hpp"
#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t most_sparse_aspects = 8u;

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

}

bool VulkanBackend::refuse_sparse(const char *what)
{
    AV_SCOPE("VulkanBackend::refuse_sparse");
    lines_.write(what);
    lost_ = true;
    return false;
}

bool VulkanBackend::opaque_admitted(const VkSparseMemoryBind *binds, uint32_t count, const VkMemoryRequirements &needs,
                                    bool buffer)
{
    AV_SCOPE("VulkanBackend::opaque_admitted");
    for (uint32_t at = 0u; at < count; at++) {
        const VkSparseMemoryBind &bind = binds[at];
        if (!sparse_.opaque_fits(bind, needs, buffer))
            return refuse_sparse("a sparse bind names a range outside its resource or off its sparse blocks");
        if (bind.memory != VK_NULL_HANDLE && !bind_fits("a sparse range", bind.memory, bind.memoryOffset, bind.size))
            return refuse_sparse("a sparse bind reaches past the end of its memory");
    }
    return true;
}

bool VulkanBackend::image_blocks_admitted(VkDevice device, const VkSparseImageMemoryBindInfo &info)
{
    AV_SCOPE("VulkanBackend::image_blocks_admitted");
    if (!sparse_.image(number(device), number(info.image)))
        return refuse_sparse("a sparse image bind names an image not made for sparse binding");
    VkMemoryRequirements needs = {};
    RealVulkanDispatch::on_vkGetImageMemoryRequirements(device, info.image, &needs);
    VkSparseImageMemoryRequirements aspects[most_sparse_aspects] = {};
    uint32_t                        reported = most_sparse_aspects;
    RealVulkanDispatch::on_vkGetImageSparseMemoryRequirements(device, info.image, &reported, aspects);
    if (reported > most_sparse_aspects) reported = most_sparse_aspects;
    for (uint32_t at = 0u; at < info.bindCount; at++) {
        const VkSparseImageMemoryBind &bind = info.pBinds[at];
        uint64_t                       bytes = 0u;
        if (!sparse_.blocks_fit(number(device), number(info.image), bind, aspects, reported, needs.alignment, bytes))
            return refuse_sparse("a sparse image bind names blocks outside its image or off its sparse blocks");
        if (bind.memory != VK_NULL_HANDLE &&
            !bind_fits("a sparse image block range", bind.memory, bind.memoryOffset, bytes))
            return refuse_sparse("a sparse image bind reaches past the end of its memory");
    }
    return true;
}

// Every sparse bind is checked before any reaches the driver, as vkBindBufferMemory and vkBindImageMemory are: the
// resource was made for sparse binding on this device, the range lies inside the resource and on its sparse blocks,
// and the memory holds every byte bound.
bool VulkanBackend::sparse_admitted(VkDevice device, const VkBindSparseInfo *binds, uint32_t count)
{
    AV_SCOPE("VulkanBackend::sparse_admitted");
    const uint64_t owner = number(device);
    for (uint32_t at = 0u; at < count; at++) {
        const VkBindSparseInfo &info = binds[at];
        for (uint32_t index = 0u; index < info.bufferBindCount; index++) {
            const VkSparseBufferMemoryBindInfo &buffer = info.pBufferBinds[index];
            if (!sparse_.buffer(owner, number(buffer.buffer)))
                return refuse_sparse("a sparse buffer bind names a buffer not made for sparse binding");
            VkMemoryRequirements needs = {};
            RealVulkanDispatch::on_vkGetBufferMemoryRequirements(device, buffer.buffer, &needs);
            if (!opaque_admitted(buffer.pBinds, buffer.bindCount, needs, true)) return false;
        }
        for (uint32_t index = 0u; index < info.imageOpaqueBindCount; index++) {
            const VkSparseImageOpaqueMemoryBindInfo &image = info.pImageOpaqueBinds[index];
            if (!sparse_.image(owner, number(image.image)))
                return refuse_sparse("a sparse opaque bind names an image not made for sparse binding");
            VkMemoryRequirements needs = {};
            RealVulkanDispatch::on_vkGetImageMemoryRequirements(device, image.image, &needs);
            if (!opaque_admitted(image.pBinds, image.bindCount, needs, false)) return false;
        }
        for (uint32_t index = 0u; index < info.imageBindCount; index++)
            if (!image_blocks_admitted(device, info.pImageBinds[index])) return false;
    }
    return true;
}

// Each resource keeps the memory bound into it, as a regular bind does, so memory the guest frees stays alive until
// the resource is destroyed and the GPU is done with it.
bool VulkanBackend::sparse_held(VkDevice device, const VkBindSparseInfo *binds, uint32_t count)
{
    AV_SCOPE("VulkanBackend::sparse_held");
    const uint64_t owner = number(device);
    for (uint32_t at = 0u; at < count; at++) {
        const VkBindSparseInfo &info = binds[at];
        for (uint32_t index = 0u; index < info.bufferBindCount; index++) {
            const VkSparseBufferMemoryBindInfo &buffer = info.pBufferBinds[index];
            for (uint32_t bind = 0u; bind < buffer.bindCount; bind++)
                if (!guard_.depends(number(buffer.buffer), number(buffer.pBinds[bind].memory), owner)) return false;
        }
        for (uint32_t index = 0u; index < info.imageOpaqueBindCount; index++) {
            const VkSparseImageOpaqueMemoryBindInfo &image = info.pImageOpaqueBinds[index];
            for (uint32_t bind = 0u; bind < image.bindCount; bind++)
                if (!guard_.depends(number(image.image), number(image.pBinds[bind].memory), owner)) return false;
        }
        for (uint32_t index = 0u; index < info.imageBindCount; index++) {
            const VkSparseImageMemoryBindInfo &image = info.pImageBinds[index];
            for (uint32_t bind = 0u; bind < image.bindCount; bind++)
                if (!guard_.depends(number(image.image), number(image.pBinds[bind].memory), owner)) return false;
        }
    }
    return true;
}

}
