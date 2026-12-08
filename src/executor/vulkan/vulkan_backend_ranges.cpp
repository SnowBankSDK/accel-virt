#include "executor/vulkan/vulkan_backend.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint64_t draw_bytes = sizeof(VkDrawIndirectCommand);
constexpr uint64_t indexed_bytes = sizeof(VkDrawIndexedIndirectCommand);
constexpr uint64_t dispatch_bytes = sizeof(VkDispatchIndirectCommand);
constexpr uint64_t mesh_bytes = sizeof(VkDrawMeshTasksIndirectCommandEXT);
constexpr const char *buffer_refused =
    "a recorded command names bytes outside its buffer; refused and the device is lost";
constexpr const char *image_refused =
    "a recorded command names a subresource or region outside its image; refused and the device is lost";
constexpr const char *query_refused =
    "a recorded command names queries outside its query pool or of another type; refused and the device is lost";
constexpr const char *pass_refused =
    "a recorded command names a subpass its render pass does not have; refused and the device is lost";
constexpr const char *begin_refused =
    "a render pass begin names a framebuffer of another attachment count, too few views for an imageless framebuffer, "
    "too few clear values for the attachments its pass clears, or sample locations for attachments or subpasses its "
    "pass does not have; refused and the device is lost";
constexpr const char *locations_refused =
    "a render pass begin's sample locations exceed the device's sample location grid; refused and the device is lost";

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

}

void VulkanBackend::on_vkCmdCopyBuffer2(VkCommandBuffer commandBuffer, const VkCopyBufferInfo2 *pCopyBufferInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyBuffer2");
    if (!ranges_.copies(*pCopyBufferInfo)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdCopyBuffer2(commandBuffer, pCopyBufferInfo);
}

void VulkanBackend::on_vkCmdCopyBuffer2KHR(VkCommandBuffer commandBuffer, const VkCopyBufferInfo2 *pCopyBufferInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyBuffer2KHR");
    on_vkCmdCopyBuffer2(commandBuffer, pCopyBufferInfo);
}

void VulkanBackend::on_vkCmdUpdateBuffer(VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset,
                                         VkDeviceSize dataSize, const void *pData)
{
    AV_SCOPE("VulkanBackend::on_vkCmdUpdateBuffer");
    if (!ranges_.records(dstBuffer, dstOffset, 1u, 0u, dataSize)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdUpdateBuffer(commandBuffer, dstBuffer, dstOffset, dataSize, pData);
}

void VulkanBackend::on_vkCmdBindIndexBuffer(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                            VkIndexType indexType)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindIndexBuffer");
    if (!ranges_.indices(buffer, offset, VK_WHOLE_SIZE)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBindIndexBuffer(commandBuffer, buffer, offset, indexType);
}

void VulkanBackend::on_vkCmdBindIndexBuffer2KHR(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                                VkDeviceSize size, VkIndexType indexType)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindIndexBuffer2KHR");
    if (!ranges_.indices(buffer, offset, size)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBindIndexBuffer2KHR(commandBuffer, buffer, offset, size, indexType);
}

void VulkanBackend::on_vkCmdDrawIndirect(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                         uint32_t drawCount, uint32_t stride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawIndirect");
    if (!bound_for(commandBuffer, BoundPipelines::Action::draw)) return;
    if (!ranges_.records(buffer, offset, drawCount, stride, draw_bytes)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdDrawIndirect(commandBuffer, buffer, offset, drawCount, stride);
}

void VulkanBackend::on_vkCmdDrawIndexedIndirect(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                                uint32_t drawCount, uint32_t stride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawIndexedIndirect");
    if (!bound_for(commandBuffer, BoundPipelines::Action::draw)) return;
    if (!ranges_.records(buffer, offset, drawCount, stride, indexed_bytes)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdDrawIndexedIndirect(commandBuffer, buffer, offset, drawCount, stride);
}

void VulkanBackend::on_vkCmdDrawIndirectCount(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                              VkBuffer countBuffer, VkDeviceSize countBufferOffset,
                                              uint32_t maxDrawCount, uint32_t stride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawIndirectCount");
    if (!bound_for(commandBuffer, BoundPipelines::Action::draw)) return;
    if (!(ranges_.records(buffer, offset, maxDrawCount, stride, draw_bytes) &&
          ranges_.word(countBuffer, countBufferOffset))) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdDrawIndirectCount(commandBuffer, buffer, offset, countBuffer, countBufferOffset,
                                                  maxDrawCount, stride);
}

void VulkanBackend::on_vkCmdDrawIndirectCountKHR(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                                 VkBuffer countBuffer, VkDeviceSize countBufferOffset,
                                                 uint32_t maxDrawCount, uint32_t stride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawIndirectCountKHR");
    on_vkCmdDrawIndirectCount(commandBuffer, buffer, offset, countBuffer, countBufferOffset, maxDrawCount, stride);
}

void VulkanBackend::on_vkCmdDrawIndexedIndirectCount(VkCommandBuffer commandBuffer, VkBuffer buffer,
                                                     VkDeviceSize offset, VkBuffer countBuffer,
                                                     VkDeviceSize countBufferOffset, uint32_t maxDrawCount,
                                                     uint32_t stride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawIndexedIndirectCount");
    if (!bound_for(commandBuffer, BoundPipelines::Action::draw)) return;
    if (!(ranges_.records(buffer, offset, maxDrawCount, stride, indexed_bytes) &&
          ranges_.word(countBuffer, countBufferOffset))) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdDrawIndexedIndirectCount(commandBuffer, buffer, offset, countBuffer, countBufferOffset,
                                                         maxDrawCount, stride);
}

void VulkanBackend::on_vkCmdDrawIndexedIndirectCountKHR(VkCommandBuffer commandBuffer, VkBuffer buffer,
                                                        VkDeviceSize offset, VkBuffer countBuffer,
                                                        VkDeviceSize countBufferOffset, uint32_t maxDrawCount,
                                                        uint32_t stride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawIndexedIndirectCountKHR");
    on_vkCmdDrawIndexedIndirectCount(commandBuffer, buffer, offset, countBuffer, countBufferOffset, maxDrawCount,
                                     stride);
}

void VulkanBackend::on_vkCmdDispatchIndirect(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDispatchIndirect");
    if (!bound_for(commandBuffer, BoundPipelines::Action::dispatch)) return;
    if (!ranges_.records(buffer, offset, 1u, 0u, dispatch_bytes)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdDispatchIndirect(commandBuffer, buffer, offset);
}

void VulkanBackend::on_vkCmdDrawMeshTasksIndirectEXT(VkCommandBuffer commandBuffer, VkBuffer buffer,
                                                     VkDeviceSize offset, uint32_t drawCount, uint32_t stride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawMeshTasksIndirectEXT");
    if (!bound_for(commandBuffer, BoundPipelines::Action::mesh_draw)) return;
    if (!ranges_.records(buffer, offset, drawCount, stride, mesh_bytes)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdDrawMeshTasksIndirectEXT(commandBuffer, buffer, offset, drawCount, stride);
}

void VulkanBackend::on_vkCmdDrawMeshTasksIndirectCountEXT(VkCommandBuffer commandBuffer, VkBuffer buffer,
                                                          VkDeviceSize offset, VkBuffer countBuffer,
                                                          VkDeviceSize countBufferOffset, uint32_t maxDrawCount,
                                                          uint32_t stride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawMeshTasksIndirectCountEXT");
    if (!bound_for(commandBuffer, BoundPipelines::Action::mesh_draw)) return;
    if (!(ranges_.records(buffer, offset, maxDrawCount, stride, mesh_bytes) &&
          ranges_.word(countBuffer, countBufferOffset))) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdDrawMeshTasksIndirectCountEXT(commandBuffer, buffer, offset, countBuffer,
                                                              countBufferOffset, maxDrawCount, stride);
}

void VulkanBackend::on_vkCmdDrawIndirectByteCountEXT(VkCommandBuffer commandBuffer, uint32_t instanceCount,
                                                     uint32_t firstInstance, VkBuffer counterBuffer,
                                                     VkDeviceSize counterBufferOffset, uint32_t counterOffset,
                                                     uint32_t vertexStride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawIndirectByteCountEXT");
    if (!bound_for(commandBuffer, BoundPipelines::Action::draw)) return;
    if (!ranges_.word(counterBuffer, counterBufferOffset)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdDrawIndirectByteCountEXT(commandBuffer, instanceCount, firstInstance, counterBuffer,
                                                         counterBufferOffset, counterOffset, vertexStride);
}

void VulkanBackend::on_vkCmdBeginConditionalRenderingEXT(
    VkCommandBuffer commandBuffer, const VkConditionalRenderingBeginInfoEXT *pConditionalRenderingBegin)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginConditionalRenderingEXT");
    if (!ranges_.word(pConditionalRenderingBegin->buffer, pConditionalRenderingBegin->offset)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBeginConditionalRenderingEXT(commandBuffer, pConditionalRenderingBegin);
}

void VulkanBackend::on_vkCmdWriteBufferMarkerAMD(VkCommandBuffer commandBuffer,
                                                 VkPipelineStageFlagBits pipelineStage, VkBuffer dstBuffer,
                                                 VkDeviceSize dstOffset, uint32_t marker)
{
    AV_SCOPE("VulkanBackend::on_vkCmdWriteBufferMarkerAMD");
    if (!ranges_.word(dstBuffer, dstOffset)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdWriteBufferMarkerAMD(commandBuffer, pipelineStage, dstBuffer, dstOffset, marker);
}

void VulkanBackend::on_vkCmdWriteBufferMarker2AMD(VkCommandBuffer commandBuffer, VkPipelineStageFlags2 stage,
                                                  VkBuffer dstBuffer, VkDeviceSize dstOffset, uint32_t marker)
{
    AV_SCOPE("VulkanBackend::on_vkCmdWriteBufferMarker2AMD");
    if (!ranges_.word(dstBuffer, dstOffset)) {
        refuse_addresses(buffer_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdWriteBufferMarker2AMD(commandBuffer, stage, dstBuffer, dstOffset, marker);
}

void VulkanBackend::on_vkCmdCopyQueryPoolResults(VkCommandBuffer commandBuffer, VkQueryPool queryPool,
                                                 uint32_t firstQuery, uint32_t queryCount, VkBuffer dstBuffer,
                                                 VkDeviceSize dstOffset, VkDeviceSize stride,
                                                 VkQueryResultFlags flags)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyQueryPoolResults");
    if (!ranges_.results(queryPool, firstQuery, queryCount, dstBuffer, dstOffset, stride, flags)) {
        refuse_addresses(query_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdCopyQueryPoolResults(commandBuffer, queryPool, firstQuery, queryCount, dstBuffer,
                                                     dstOffset, stride, flags);
}

void VulkanBackend::on_vkCmdResetQueryPool(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t firstQuery,
                                           uint32_t queryCount)
{
    AV_SCOPE("VulkanBackend::on_vkCmdResetQueryPool");
    if (!ranges_.queries(queryPool, firstQuery, queryCount)) {
        refuse_addresses(query_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdResetQueryPool(commandBuffer, queryPool, firstQuery, queryCount);
}

void VulkanBackend::on_vkCmdBeginQuery(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query,
                                       VkQueryControlFlags flags)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginQuery");
    if (!ranges_.begins(queryPool, query, passes_.views(number(commandBuffer)))) {
        refuse_addresses(query_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBeginQuery(commandBuffer, queryPool, query, flags);
}

void VulkanBackend::on_vkCmdEndQuery(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query)
{
    AV_SCOPE("VulkanBackend::on_vkCmdEndQuery");
    if (!ranges_.begins(queryPool, query, passes_.views(number(commandBuffer)))) {
        refuse_addresses(query_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdEndQuery(commandBuffer, queryPool, query);
}

void VulkanBackend::on_vkCmdBeginQueryIndexedEXT(VkCommandBuffer commandBuffer, VkQueryPool queryPool,
                                                 uint32_t query, VkQueryControlFlags flags, uint32_t index)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginQueryIndexedEXT");
    if (!ranges_.begins(queryPool, query, passes_.views(number(commandBuffer)))) {
        refuse_addresses(query_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBeginQueryIndexedEXT(commandBuffer, queryPool, query, flags, index);
}

void VulkanBackend::on_vkCmdEndQueryIndexedEXT(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query,
                                               uint32_t index)
{
    AV_SCOPE("VulkanBackend::on_vkCmdEndQueryIndexedEXT");
    if (!ranges_.begins(queryPool, query, passes_.views(number(commandBuffer)))) {
        refuse_addresses(query_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdEndQueryIndexedEXT(commandBuffer, queryPool, query, index);
}

void VulkanBackend::on_vkCmdWriteTimestamp(VkCommandBuffer commandBuffer, VkPipelineStageFlagBits pipelineStage,
                                           VkQueryPool queryPool, uint32_t query)
{
    AV_SCOPE("VulkanBackend::on_vkCmdWriteTimestamp");
    if (!ranges_.stamps(queryPool, query, passes_.views(number(commandBuffer)))) {
        refuse_addresses(query_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdWriteTimestamp(commandBuffer, pipelineStage, queryPool, query);
}

void VulkanBackend::on_vkCmdWriteTimestamp2(VkCommandBuffer commandBuffer, VkPipelineStageFlags2 stage,
                                            VkQueryPool queryPool, uint32_t query)
{
    AV_SCOPE("VulkanBackend::on_vkCmdWriteTimestamp2");
    if (!ranges_.stamps(queryPool, query, passes_.views(number(commandBuffer)))) {
        refuse_addresses(query_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdWriteTimestamp2(commandBuffer, stage, queryPool, query);
}

void VulkanBackend::on_vkCmdWriteTimestamp2KHR(VkCommandBuffer commandBuffer, VkPipelineStageFlags2 stage,
                                               VkQueryPool queryPool, uint32_t query)
{
    AV_SCOPE("VulkanBackend::on_vkCmdWriteTimestamp2KHR");
    on_vkCmdWriteTimestamp2(commandBuffer, stage, queryPool, query);
}

void VulkanBackend::on_vkCmdWriteAccelerationStructuresPropertiesKHR(
    VkCommandBuffer commandBuffer, uint32_t accelerationStructureCount,
    const VkAccelerationStructureKHR *pAccelerationStructures, VkQueryType queryType, VkQueryPool queryPool,
    uint32_t firstQuery)
{
    AV_SCOPE("VulkanBackend::on_vkCmdWriteAccelerationStructuresPropertiesKHR");
    if (!ranges_.describes(queryPool, firstQuery, accelerationStructureCount, queryType)) {
        refuse_addresses(query_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdWriteAccelerationStructuresPropertiesKHR(commandBuffer, accelerationStructureCount,
                                                                         pAccelerationStructures, queryType, queryPool,
                                                                         firstQuery);
}

void VulkanBackend::on_vkCmdCopyImage2(VkCommandBuffer commandBuffer, const VkCopyImageInfo2 *pCopyImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyImage2");
    if (!ranges_.copies(*pCopyImageInfo)) {
        refuse_addresses(image_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdCopyImage2(commandBuffer, pCopyImageInfo);
}

void VulkanBackend::on_vkCmdCopyImage2KHR(VkCommandBuffer commandBuffer, const VkCopyImageInfo2 *pCopyImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyImage2KHR");
    on_vkCmdCopyImage2(commandBuffer, pCopyImageInfo);
}

void VulkanBackend::on_vkCmdCopyBufferToImage2(VkCommandBuffer commandBuffer,
                                               const VkCopyBufferToImageInfo2 *pCopyBufferToImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyBufferToImage2");
    if (!ranges_.loads(*pCopyBufferToImageInfo)) {
        refuse_addresses(image_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdCopyBufferToImage2(commandBuffer, pCopyBufferToImageInfo);
}

void VulkanBackend::on_vkCmdCopyBufferToImage2KHR(VkCommandBuffer commandBuffer,
                                                  const VkCopyBufferToImageInfo2 *pCopyBufferToImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyBufferToImage2KHR");
    on_vkCmdCopyBufferToImage2(commandBuffer, pCopyBufferToImageInfo);
}

void VulkanBackend::on_vkCmdCopyImageToBuffer2(VkCommandBuffer commandBuffer,
                                               const VkCopyImageToBufferInfo2 *pCopyImageToBufferInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyImageToBuffer2");
    if (!ranges_.stores(*pCopyImageToBufferInfo)) {
        refuse_addresses(image_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdCopyImageToBuffer2(commandBuffer, pCopyImageToBufferInfo);
}

void VulkanBackend::on_vkCmdCopyImageToBuffer2KHR(VkCommandBuffer commandBuffer,
                                                  const VkCopyImageToBufferInfo2 *pCopyImageToBufferInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyImageToBuffer2KHR");
    on_vkCmdCopyImageToBuffer2(commandBuffer, pCopyImageToBufferInfo);
}

void VulkanBackend::on_vkCmdBlitImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout,
                                      VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount,
                                      const VkImageBlit *pRegions, VkFilter filter)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBlitImage");
    if (!ranges_.blits(srcImage, dstImage, regionCount, pRegions)) {
        refuse_addresses(image_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBlitImage(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout,
                                          regionCount, pRegions, filter);
}

void VulkanBackend::on_vkCmdBlitImage2(VkCommandBuffer commandBuffer, const VkBlitImageInfo2 *pBlitImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBlitImage2");
    if (!ranges_.blits(*pBlitImageInfo)) {
        refuse_addresses(image_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBlitImage2(commandBuffer, pBlitImageInfo);
}

void VulkanBackend::on_vkCmdBlitImage2KHR(VkCommandBuffer commandBuffer, const VkBlitImageInfo2 *pBlitImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBlitImage2KHR");
    on_vkCmdBlitImage2(commandBuffer, pBlitImageInfo);
}

void VulkanBackend::on_vkCmdResolveImage(VkCommandBuffer commandBuffer, VkImage srcImage,
                                         VkImageLayout srcImageLayout, VkImage dstImage,
                                         VkImageLayout dstImageLayout, uint32_t regionCount,
                                         const VkImageResolve *pRegions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdResolveImage");
    if (!ranges_.resolves(srcImage, dstImage, regionCount, pRegions)) {
        refuse_addresses(image_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdResolveImage(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout,
                                             regionCount, pRegions);
}

void VulkanBackend::on_vkCmdResolveImage2(VkCommandBuffer commandBuffer, const VkResolveImageInfo2 *pResolveImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdResolveImage2");
    if (!ranges_.resolves(*pResolveImageInfo)) {
        refuse_addresses(image_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdResolveImage2(commandBuffer, pResolveImageInfo);
}

void VulkanBackend::on_vkCmdResolveImage2KHR(VkCommandBuffer commandBuffer,
                                             const VkResolveImageInfo2 *pResolveImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdResolveImage2KHR");
    on_vkCmdResolveImage2(commandBuffer, pResolveImageInfo);
}

void VulkanBackend::on_vkCmdClearColorImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout imageLayout,
                                            const VkClearColorValue *pColor, uint32_t rangeCount,
                                            const VkImageSubresourceRange *pRanges)
{
    AV_SCOPE("VulkanBackend::on_vkCmdClearColorImage");
    if (!ranges_.ranges(image, rangeCount, pRanges)) {
        refuse_addresses(image_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdClearColorImage(commandBuffer, image, imageLayout, pColor, rangeCount, pRanges);
}

void VulkanBackend::on_vkCmdClearDepthStencilImage(VkCommandBuffer commandBuffer, VkImage image,
                                                   VkImageLayout imageLayout,
                                                   const VkClearDepthStencilValue *pDepthStencil,
                                                   uint32_t rangeCount, const VkImageSubresourceRange *pRanges)
{
    AV_SCOPE("VulkanBackend::on_vkCmdClearDepthStencilImage");
    if (!ranges_.ranges(image, rangeCount, pRanges)) {
        refuse_addresses(image_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdClearDepthStencilImage(commandBuffer, image, imageLayout, pDepthStencil, rangeCount,
                                                       pRanges);
}

bool VulkanBackend::pass_begun(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo &begin)
{
    AV_SCOPE("VulkanBackend::pass_begun");
    if (!state_of(commandBuffer).pass_locations(begin)) return refuse_addresses(locations_refused);
    if (passes_.begin(number(commandBuffer), begin) == Status::ok) return true;
    return refuse_addresses(begin_refused);
}

void VulkanBackend::on_vkCmdBeginRenderPass(VkCommandBuffer commandBuffer,
                                            const VkRenderPassBeginInfo *pRenderPassBegin, VkSubpassContents contents)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginRenderPass");
    if (!pass_begun(commandBuffer, *pRenderPassBegin)) return;
    RealVulkanDispatch::on_vkCmdBeginRenderPass(commandBuffer, pRenderPassBegin, contents);
}

void VulkanBackend::on_vkCmdBeginRenderPass2(VkCommandBuffer commandBuffer,
                                             const VkRenderPassBeginInfo *pRenderPassBegin,
                                             const VkSubpassBeginInfo *pSubpassBeginInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginRenderPass2");
    if (!pass_begun(commandBuffer, *pRenderPassBegin)) return;
    RealVulkanDispatch::on_vkCmdBeginRenderPass2(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
}

void VulkanBackend::on_vkCmdBeginRenderPass2KHR(VkCommandBuffer commandBuffer,
                                                const VkRenderPassBeginInfo *pRenderPassBegin,
                                                const VkSubpassBeginInfo *pSubpassBeginInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginRenderPass2KHR");
    on_vkCmdBeginRenderPass2(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
}

void VulkanBackend::on_vkCmdNextSubpass(VkCommandBuffer commandBuffer, VkSubpassContents contents)
{
    AV_SCOPE("VulkanBackend::on_vkCmdNextSubpass");
    if (!passes_.next(number(commandBuffer))) {
        refuse_addresses(pass_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdNextSubpass(commandBuffer, contents);
}

void VulkanBackend::on_vkCmdNextSubpass2(VkCommandBuffer commandBuffer, const VkSubpassBeginInfo *pSubpassBeginInfo,
                                         const VkSubpassEndInfo *pSubpassEndInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdNextSubpass2");
    if (!passes_.next(number(commandBuffer))) {
        refuse_addresses(pass_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdNextSubpass2(commandBuffer, pSubpassBeginInfo, pSubpassEndInfo);
}

void VulkanBackend::on_vkCmdNextSubpass2KHR(VkCommandBuffer commandBuffer,
                                            const VkSubpassBeginInfo *pSubpassBeginInfo,
                                            const VkSubpassEndInfo *pSubpassEndInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdNextSubpass2KHR");
    on_vkCmdNextSubpass2(commandBuffer, pSubpassBeginInfo, pSubpassEndInfo);
}

void VulkanBackend::on_vkCmdEndRenderPass(VkCommandBuffer commandBuffer)
{
    AV_SCOPE("VulkanBackend::on_vkCmdEndRenderPass");
    passes_.end(number(commandBuffer));
    RealVulkanDispatch::on_vkCmdEndRenderPass(commandBuffer);
}

void VulkanBackend::on_vkCmdEndRenderPass2(VkCommandBuffer commandBuffer, const VkSubpassEndInfo *pSubpassEndInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdEndRenderPass2");
    passes_.end(number(commandBuffer));
    RealVulkanDispatch::on_vkCmdEndRenderPass2(commandBuffer, pSubpassEndInfo);
}

void VulkanBackend::on_vkCmdEndRenderPass2KHR(VkCommandBuffer commandBuffer, const VkSubpassEndInfo *pSubpassEndInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdEndRenderPass2KHR");
    on_vkCmdEndRenderPass2(commandBuffer, pSubpassEndInfo);
}

void VulkanBackend::on_vkCmdEndRendering(VkCommandBuffer commandBuffer)
{
    AV_SCOPE("VulkanBackend::on_vkCmdEndRendering");
    passes_.end(number(commandBuffer));
    RealVulkanDispatch::on_vkCmdEndRendering(commandBuffer);
}

void VulkanBackend::on_vkCmdEndRenderingKHR(VkCommandBuffer commandBuffer)
{
    AV_SCOPE("VulkanBackend::on_vkCmdEndRenderingKHR");
    on_vkCmdEndRendering(commandBuffer);
}

VkResult VulkanBackend::on_vkTransitionImageLayoutEXT(VkDevice device, uint32_t transitionCount,
                                                     const VkHostImageLayoutTransitionInfo *pTransitions)
{
    AV_SCOPE("VulkanBackend::on_vkTransitionImageLayoutEXT");
    if (!ranges_.transitions(transitionCount, pTransitions)) {
        refuse_addresses(image_refused);
        return VK_ERROR_DEVICE_LOST;
    }
    return RealVulkanDispatch::on_vkTransitionImageLayoutEXT(device, transitionCount, pTransitions);
}

void VulkanBackend::on_vkCmdCopyBuffer(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkBuffer dstBuffer,
                                       uint32_t regionCount, const VkBufferCopy *pRegions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyBuffer");
    if (!ranges_.copies(srcBuffer, dstBuffer, regionCount, pRegions)) {
        refuse_addresses(buffer_refused);
        return;
    }
    for (uint32_t region = 0u; region < regionCount && pRegions != nullptr; region++)
        work_window_.add(pRegions[region].size);
    RealVulkanDispatch::on_vkCmdCopyBuffer(commandBuffer, srcBuffer, dstBuffer, regionCount, pRegions);
}

void VulkanBackend::on_vkCmdFillBuffer(VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset,
                                       VkDeviceSize size, uint32_t data)
{
    AV_SCOPE("VulkanBackend::on_vkCmdFillBuffer");
    if (!ranges_.range(dstBuffer, dstOffset, size)) {
        refuse_addresses(buffer_refused);
        return;
    }
    work_window_.add(size == VK_WHOLE_SIZE ? GpuWorkWindow::window_bytes : size);
    RealVulkanDispatch::on_vkCmdFillBuffer(commandBuffer, dstBuffer, dstOffset, size, data);
}

void VulkanBackend::on_vkCmdCopyImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout,
                                      VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount,
                                      const VkImageCopy *pRegions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyImage");
    if (!ranges_.copies(srcImage, dstImage, regionCount, pRegions)) {
        refuse_addresses(image_refused);
        return;
    }
    for (uint32_t region = 0u; region < regionCount && pRegions != nullptr; region++)
        work_window_.add(uint64_t{pRegions[region].extent.width} * pRegions[region].extent.height *
                         pRegions[region].extent.depth * 4u);
    RealVulkanDispatch::on_vkCmdCopyImage(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout,
                                          regionCount, pRegions);
}

void VulkanBackend::on_vkCmdCopyBufferToImage(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkImage dstImage,
                                              VkImageLayout dstImageLayout, uint32_t regionCount,
                                              const VkBufferImageCopy *pRegions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyBufferToImage");
    if (!ranges_.loads(srcBuffer, dstImage, regionCount, pRegions)) {
        refuse_addresses(image_refused);
        return;
    }
    for (uint32_t region = 0u; region < regionCount && pRegions != nullptr; region++)
        work_window_.add(uint64_t{pRegions[region].imageExtent.width} * pRegions[region].imageExtent.height *
                         pRegions[region].imageExtent.depth * 4u);
    RealVulkanDispatch::on_vkCmdCopyBufferToImage(commandBuffer, srcBuffer, dstImage, dstImageLayout, regionCount,
                                                  pRegions);
}

void VulkanBackend::on_vkCmdCopyImageToBuffer(VkCommandBuffer commandBuffer, VkImage srcImage,
                                              VkImageLayout srcImageLayout, VkBuffer dstBuffer, uint32_t regionCount,
                                              const VkBufferImageCopy *pRegions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyImageToBuffer");
    if (!ranges_.stores(srcImage, dstBuffer, regionCount, pRegions)) {
        refuse_addresses(image_refused);
        return;
    }
    for (uint32_t region = 0u; region < regionCount && pRegions != nullptr; region++)
        work_window_.add(uint64_t{pRegions[region].imageExtent.width} * pRegions[region].imageExtent.height *
                         pRegions[region].imageExtent.depth * 4u);
    RealVulkanDispatch::on_vkCmdCopyImageToBuffer(commandBuffer, srcImage, srcImageLayout, dstBuffer, regionCount,
                                                  pRegions);
}

}
