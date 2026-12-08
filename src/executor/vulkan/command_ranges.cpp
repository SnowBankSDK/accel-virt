#include "executor/vulkan/command_ranges.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/vulkan/image_subresources.hpp"
#include "executor/vulkan/vulkan_addresses.hpp"
#include "executor/vulkan/vulkan_query_pools.hpp"

namespace av {

namespace {

constexpr uint64_t word_bytes = 4u;

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

VkImageCopy2 widened(const VkImageCopy &region)
{
    AV_SCOPE("widened");
    return VkImageCopy2{VK_STRUCTURE_TYPE_IMAGE_COPY_2, nullptr, region.srcSubresource, region.srcOffset,
                        region.dstSubresource, region.dstOffset, region.extent};
}

VkBufferImageCopy2 widened(const VkBufferImageCopy &region)
{
    AV_SCOPE("widened");
    return VkBufferImageCopy2{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2, nullptr, region.bufferOffset,
                              region.bufferRowLength, region.bufferImageHeight, region.imageSubresource,
                              region.imageOffset, region.imageExtent};
}

VkImageBlit2 widened(const VkImageBlit &region)
{
    AV_SCOPE("widened");
    return VkImageBlit2{VK_STRUCTURE_TYPE_IMAGE_BLIT_2,
                        nullptr,
                        region.srcSubresource,
                        {region.srcOffsets[0], region.srcOffsets[1]},
                        region.dstSubresource,
                        {region.dstOffsets[0], region.dstOffsets[1]}};
}

VkImageResolve2 widened(const VkImageResolve &region)
{
    AV_SCOPE("widened");
    return VkImageResolve2{VK_STRUCTURE_TYPE_IMAGE_RESOLVE_2, nullptr, region.srcSubresource, region.srcOffset,
                           region.dstSubresource, region.dstOffset, region.extent};
}

bool listed(const void *items, uint32_t count)
{
    AV_SCOPE("listed");
    return items != nullptr || count == 0u;
}

}

CommandRanges::CommandRanges(const VulkanAddresses &buffers, const ImageSubresources &images,
                             const VulkanQueryPools &queries)
    : buffers_(buffers), images_(images), queries_(queries)
{
    AV_SCOPE("CommandRanges::CommandRanges");
}

bool CommandRanges::range(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize bytes) const
{
    AV_SCOPE("CommandRanges::range");
    return buffers_.range_held(number(buffer), offset, bytes);
}

bool CommandRanges::records(VkBuffer buffer, VkDeviceSize offset, uint32_t count, uint32_t stride, uint64_t each) const
{
    AV_SCOPE("CommandRanges::records");
    return buffers_.records_held(number(buffer), offset, count, stride, each);
}

bool CommandRanges::word(VkBuffer buffer, VkDeviceSize offset) const
{
    AV_SCOPE("CommandRanges::word");
    return records(buffer, offset, 1u, 0u, word_bytes);
}

// An index buffer may be unbound with VK_NULL_HANDLE, and then names no bytes.
bool CommandRanges::indices(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize bytes) const
{
    AV_SCOPE("CommandRanges::indices");
    if (buffer == VK_NULL_HANDLE) return offset == 0u;
    return range(buffer, offset, bytes);
}

bool CommandRanges::copies(VkBuffer from, VkBuffer to, uint32_t count, const VkBufferCopy *regions) const
{
    AV_SCOPE("CommandRanges::copies");
    if (!listed(regions, count)) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!records(from, regions[at].srcOffset, 1u, 0u, regions[at].size) ||
            !records(to, regions[at].dstOffset, 1u, 0u, regions[at].size))
            return false;
    return true;
}

bool CommandRanges::copies(const VkCopyBufferInfo2 &copy) const
{
    AV_SCOPE("CommandRanges::copies");
    if (!listed(copy.pRegions, copy.regionCount)) return false;
    for (uint32_t at = 0u; at < copy.regionCount; at++)
        if (!records(copy.srcBuffer, copy.pRegions[at].srcOffset, 1u, 0u, copy.pRegions[at].size) ||
            !records(copy.dstBuffer, copy.pRegions[at].dstOffset, 1u, 0u, copy.pRegions[at].size))
            return false;
    return true;
}

// A vertex binding may be VK_NULL_HANDLE at offset zero, which reads zeros; any other names its offset and size.
bool CommandRanges::vertices(uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets,
                             const VkDeviceSize *sizes) const
{
    AV_SCOPE("CommandRanges::vertices");
    if (!listed(buffers, count) || !listed(offsets, count)) return false;
    for (uint32_t at = 0u; at < count; at++) {
        if (buffers[at] == VK_NULL_HANDLE) {
            if (offsets[at] != 0u) return false;
            continue;
        }
        if (!range(buffers[at], offsets[at], sizes != nullptr ? sizes[at] : VK_WHOLE_SIZE)) return false;
    }
    return true;
}

bool CommandRanges::feedback(uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets,
                             const VkDeviceSize *sizes) const
{
    AV_SCOPE("CommandRanges::feedback");
    if (!listed(buffers, count) || !listed(offsets, count)) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!range(buffers[at], offsets[at], sizes != nullptr ? sizes[at] : VK_WHOLE_SIZE)) return false;
    return true;
}

// Without a counter buffer, or for one left VK_NULL_HANDLE, the counter starts at zero and is not saved.
bool CommandRanges::counters(uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets) const
{
    AV_SCOPE("CommandRanges::counters");
    if (buffers == nullptr) return true;
    for (uint32_t at = 0u; at < count; at++)
        if (buffers[at] != VK_NULL_HANDLE && !word(buffers[at], offsets != nullptr ? offsets[at] : 0u)) return false;
    return true;
}

bool CommandRanges::described(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize bytes) const
{
    AV_SCOPE("CommandRanges::described");
    return buffer == VK_NULL_HANDLE || range(buffer, offset, bytes);
}

bool CommandRanges::writes(const VkWriteDescriptorSet &write) const
{
    AV_SCOPE("CommandRanges::writes");
    switch (write.descriptorType) {
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: break;
    default: return true;
    }
    if (!listed(write.pBufferInfo, write.descriptorCount)) return false;
    for (uint32_t at = 0u; at < write.descriptorCount; at++) {
        const VkDescriptorBufferInfo &info = write.pBufferInfo[at];
        if (!described(info.buffer, info.offset, info.range)) return false;
    }
    return true;
}

bool CommandRanges::view(const VkBufferViewCreateInfo &create) const
{
    AV_SCOPE("CommandRanges::view");
    return range(create.buffer, create.offset, create.range);
}

bool CommandRanges::view(const VkImageViewCreateInfo &create) const
{
    AV_SCOPE("CommandRanges::view");
    return images_.views(create);
}

bool CommandRanges::ranges(VkImage image, uint32_t count, const VkImageSubresourceRange *ranges) const
{
    AV_SCOPE("CommandRanges::ranges");
    if (!listed(ranges, count)) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!images_.admits(number(image), ranges[at])) return false;
    return true;
}

bool CommandRanges::copies(VkImage from, VkImage to, uint32_t count, const VkImageCopy *regions) const
{
    AV_SCOPE("CommandRanges::copies");
    if (!listed(regions, count)) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!images_.copy_fits(number(from), number(to), widened(regions[at]))) return false;
    return true;
}

bool CommandRanges::copies(const VkCopyImageInfo2 &copy) const
{
    AV_SCOPE("CommandRanges::copies");
    if (!listed(copy.pRegions, copy.regionCount)) return false;
    for (uint32_t at = 0u; at < copy.regionCount; at++)
        if (!images_.copy_fits(number(copy.srcImage), number(copy.dstImage), copy.pRegions[at])) return false;
    return true;
}

bool CommandRanges::loads(VkBuffer from, VkImage to, uint32_t count, const VkBufferImageCopy *regions) const
{
    AV_SCOPE("CommandRanges::loads");
    if (!listed(regions, count)) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!copied(from, to, widened(regions[at]))) return false;
    return true;
}

bool CommandRanges::loads(const VkCopyBufferToImageInfo2 &copy) const
{
    AV_SCOPE("CommandRanges::loads");
    if (!listed(copy.pRegions, copy.regionCount)) return false;
    for (uint32_t at = 0u; at < copy.regionCount; at++)
        if (!copied(copy.srcBuffer, copy.dstImage, copy.pRegions[at])) return false;
    return true;
}

bool CommandRanges::stores(VkImage from, VkBuffer to, uint32_t count, const VkBufferImageCopy *regions) const
{
    AV_SCOPE("CommandRanges::stores");
    if (!listed(regions, count)) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!copied(to, from, widened(regions[at]))) return false;
    return true;
}

bool CommandRanges::stores(const VkCopyImageToBufferInfo2 &copy) const
{
    AV_SCOPE("CommandRanges::stores");
    if (!listed(copy.pRegions, copy.regionCount)) return false;
    for (uint32_t at = 0u; at < copy.regionCount; at++)
        if (!copied(copy.dstBuffer, copy.srcImage, copy.pRegions[at])) return false;
    return true;
}

bool CommandRanges::blits(VkImage from, VkImage to, uint32_t count, const VkImageBlit *regions) const
{
    AV_SCOPE("CommandRanges::blits");
    if (!listed(regions, count)) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!images_.blit_fits(number(from), number(to), widened(regions[at]))) return false;
    return true;
}

bool CommandRanges::blits(const VkBlitImageInfo2 &blit) const
{
    AV_SCOPE("CommandRanges::blits");
    if (!listed(blit.pRegions, blit.regionCount)) return false;
    for (uint32_t at = 0u; at < blit.regionCount; at++)
        if (!images_.blit_fits(number(blit.srcImage), number(blit.dstImage), blit.pRegions[at])) return false;
    return true;
}

bool CommandRanges::resolves(VkImage from, VkImage to, uint32_t count, const VkImageResolve *regions) const
{
    AV_SCOPE("CommandRanges::resolves");
    if (!listed(regions, count)) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!images_.resolve_fits(number(from), number(to), widened(regions[at]))) return false;
    return true;
}

bool CommandRanges::resolves(const VkResolveImageInfo2 &resolve) const
{
    AV_SCOPE("CommandRanges::resolves");
    if (!listed(resolve.pRegions, resolve.regionCount)) return false;
    for (uint32_t at = 0u; at < resolve.regionCount; at++)
        if (!images_.resolve_fits(number(resolve.srcImage), number(resolve.dstImage), resolve.pRegions[at]))
            return false;
    return true;
}

bool CommandRanges::barriers(uint32_t buffer_count, const VkBufferMemoryBarrier *buffers, uint32_t image_count,
                             const VkImageMemoryBarrier *images) const
{
    AV_SCOPE("CommandRanges::barriers");
    if (!listed(buffers, buffer_count) || !listed(images, image_count)) return false;
    for (uint32_t at = 0u; at < buffer_count; at++)
        if (!range(buffers[at].buffer, buffers[at].offset, buffers[at].size)) return false;
    for (uint32_t at = 0u; at < image_count; at++)
        if (!images_.admits(number(images[at].image), images[at].subresourceRange)) return false;
    return true;
}

bool CommandRanges::barriers(uint32_t count, const VkDependencyInfo *dependencies) const
{
    AV_SCOPE("CommandRanges::barriers");
    if (!listed(dependencies, count)) return false;
    for (uint32_t at = 0u; at < count; at++) {
        const VkDependencyInfo &dependency = dependencies[at];
        if (!listed(dependency.pBufferMemoryBarriers, dependency.bufferMemoryBarrierCount) ||
            !listed(dependency.pImageMemoryBarriers, dependency.imageMemoryBarrierCount))
            return false;
        for (uint32_t buffer = 0u; buffer < dependency.bufferMemoryBarrierCount; buffer++) {
            const VkBufferMemoryBarrier2 &barrier = dependency.pBufferMemoryBarriers[buffer];
            if (!range(barrier.buffer, barrier.offset, barrier.size)) return false;
        }
        for (uint32_t image = 0u; image < dependency.imageMemoryBarrierCount; image++) {
            const VkImageMemoryBarrier2 &barrier = dependency.pImageMemoryBarriers[image];
            if (!images_.admits(number(barrier.image), barrier.subresourceRange)) return false;
        }
    }
    return true;
}

bool CommandRanges::transitions(uint32_t count, const VkHostImageLayoutTransitionInfo *transitions) const
{
    AV_SCOPE("CommandRanges::transitions");
    if (!listed(transitions, count)) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!images_.admits(number(transitions[at].image), transitions[at].subresourceRange)) return false;
    return true;
}

bool CommandRanges::queries(VkQueryPool pool, uint32_t first, uint32_t count) const
{
    AV_SCOPE("CommandRanges::queries");
    return queries_.covers(number(pool), first, count);
}

bool CommandRanges::begins(VkQueryPool pool, uint32_t query, uint32_t views) const
{
    AV_SCOPE("CommandRanges::begins");
    return queries_.begins(number(pool), query, views);
}

bool CommandRanges::stamps(VkQueryPool pool, uint32_t query, uint32_t views) const
{
    AV_SCOPE("CommandRanges::stamps");
    return queries_.stamps(number(pool), query, views);
}

// The results land from offset on, so the room after the offset is what the pool's results must fit in.
bool CommandRanges::results(VkQueryPool pool, uint32_t first, uint32_t count, VkBuffer buffer, VkDeviceSize offset,
                            VkDeviceSize stride, VkQueryResultFlags flags) const
{
    AV_SCOPE("CommandRanges::results");
    uint64_t room = 0u;
    return buffers_.room_in(number(buffer), offset, room) &&
           queries_.results_fit(number(pool), first, count, room, stride, flags);
}

bool CommandRanges::describes(VkQueryPool pool, uint32_t first, uint32_t count, VkQueryType type) const
{
    AV_SCOPE("CommandRanges::describes");
    return queries_.describes(number(pool), first, count, type);
}

bool CommandRanges::copied(VkBuffer buffer, VkImage image, const VkBufferImageCopy2 &region) const
{
    AV_SCOPE("CommandRanges::copied");
    uint64_t bytes = 0u;
    return images_.region_fits(number(image), region.imageSubresource, region.imageOffset, region.imageExtent) &&
           images_.buffer_bytes(number(image), region.imageSubresource, region.imageExtent, region.bufferRowLength,
                                region.bufferImageHeight, bytes) &&
           records(buffer, region.bufferOffset, 1u, 0u, bytes);
}

}
