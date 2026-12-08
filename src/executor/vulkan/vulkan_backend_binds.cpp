#include "executor/vulkan/vulkan_backend.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/generated/vulkan/vk_serialize.h"

namespace av {

namespace {

constexpr const char *sets_refused = "a descriptor set bind runs past its pipeline layout's sets, binds a set of another "
                                     "layout or gives another number of dynamic offsets than its sets hold; refused";
constexpr const char *dynamic_refused = "a descriptor set bind moves a dynamic buffer's range past the end of its "
                                        "buffer; refused and the device is lost";
constexpr const char *vertex_refused = "a vertex buffer bind runs past the device's vertex input bindings; refused";
constexpr const char *feedback_refused =
    "a transform feedback range runs past the device's transform feedback buffers; refused";
constexpr const char *bound_bytes_refused =
    "a vertex, transform feedback or counter buffer bind names bytes outside its buffer; refused and the device is lost";
constexpr const char *buffer_sets_refused = "a descriptor buffer set range runs past its pipeline layout's sets; refused";
constexpr const char *placement_refused =
    "a descriptor buffer offset names a buffer binding this command buffer has not bound, a set layout made without "
    "descriptor buffers, a misaligned offset, or a set that runs past its bound buffer or the range the device "
    "addresses from the binding; refused";
constexpr const char *samplers_refused = "embedded samplers are bound to a set its pipeline layout does not have; refused";

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

VulkanPipelineKind bound_kind(VkPipelineBindPoint point)
{
    AV_SCOPE("bound_kind");
    switch (vkproto::as_number(point)) {
    case VK_PIPELINE_BIND_POINT_GRAPHICS: return VulkanPipelineKind::graphics;
    case VK_PIPELINE_BIND_POINT_COMPUTE: return VulkanPipelineKind::compute;
    case VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR: return VulkanPipelineKind::ray_tracing;
    default: return VulkanPipelineKind::none;
    }
}

const VkPipelineLayoutCreateInfo *layout_chained(const void *next)
{
    AV_SCOPE("layout_chained");
    for (const auto *link = static_cast<const VkBaseInStructure *>(next); link != nullptr; link = link->pNext)
        if (link->sType == VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO)
            return reinterpret_cast<const VkPipelineLayoutCreateInfo *>(link);
    return nullptr;
}

}

// The driver casts a bound pipeline to the kind its bind point names without looking (radv_pipeline_to_compute and its
// siblings), so a pipeline binds only at the bind point of what it was made as, and a library never binds
// (VUID-vkCmdBindPipeline-pipelineBindPoint-00777, -00778, -02392, VUID-vkCmdBindPipeline-pipeline-03382).
void VulkanBackend::on_vkCmdBindPipeline(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint,
                                         VkPipeline pipeline)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindPipeline");
    if (!pipeline_is(pipeline, bound_kind(pipelineBindPoint))) {
        refuse_addresses("a pipeline was bound at another bind point than the one of what it was made as, or is a "
                         "library; the device is lost");
        return;
    }
    if (bound_.bind(number(commandBuffer), pipelineBindPoint, stages_of(vkproto::HandleKind::pipeline, number(pipeline))) !=
        Status::ok) {
        refuse_addresses("a pipeline bind could not be kept; the device is lost");
        return;
    }
    RealVulkanDispatch::on_vkCmdBindPipeline(commandBuffer, pipelineBindPoint, pipeline);
}

bool VulkanBackend::sets_admitted(VkPipelineLayout layout, const void *next, uint32_t first, const VkDescriptorSet *sets,
                                  uint32_t count, uint32_t offsets, const uint32_t *values)
{
    AV_SCOPE("VulkanBackend::sets_admitted");
    if (offsets != 0u && values == nullptr) return refuse_addresses(sets_refused);
    const VkPipelineLayoutCreateInfo *const create = layout == VK_NULL_HANDLE ? layout_chained(next) : nullptr;
    const bool fits = layout != VK_NULL_HANDLE
                          ? layouts_.binds(number(layout), first, sets, count, offsets)
                          : create != nullptr && layouts_.binds(*create, first, sets, count, offsets);
    if (!fits) return refuse_addresses(sets_refused);
    if (dynamic_ranges_.bound(sets, count, values, offsets)) return true;
    return refuse_addresses(dynamic_refused);
}

uint32_t VulkanBackend::sets_in(VkPipelineLayout layout, const void *next) const
{
    AV_SCOPE("VulkanBackend::sets_in");
    if (layout != VK_NULL_HANDLE) return layouts_.sets_of(number(layout));
    const VkPipelineLayoutCreateInfo *const create = layout_chained(next);
    return create != nullptr && create->pSetLayouts != nullptr ? create->setLayoutCount : 0u;
}

const VulkanSetLayout *VulkanBackend::set_layout_in(VkPipelineLayout layout, const void *next, uint32_t set) const
{
    AV_SCOPE("VulkanBackend::set_layout_in");
    if (layout != VK_NULL_HANDLE) return layouts_.of_pipeline(number(layout), set);
    if (set >= sets_in(layout, next)) return nullptr;
    return layouts_.layout(number(layout_chained(next)->pSetLayouts[set]));
}

bool VulkanBackend::offsets_admitted(VkCommandBuffer commandBuffer, VkPipelineLayout layout, const void *next,
                                     uint32_t first, uint32_t count, const uint32_t *indices, const VkDeviceSize *offsets)
{
    AV_SCOPE("VulkanBackend::offsets_admitted");
    const uint32_t sets = sets_in(layout, next);
    if (first > sets || count > sets - first || (count != 0u && (indices == nullptr || offsets == nullptr)))
        return refuse_addresses(buffer_sets_refused);
    for (uint32_t at = 0u; at < count; at++)
        if (!placed(commandBuffer, set_layout_in(layout, next, first + at), indices[at], offsets[at]))
            return refuse_addresses(placement_refused);
    return true;
}

bool VulkanBackend::placed(VkCommandBuffer commandBuffer, const VulkanSetLayout *set, uint32_t index, VkDeviceSize offset)
{
    AV_SCOPE("VulkanBackend::placed");
    uint64_t            footprint = 0u;
    uint64_t            address = 0u;
    VkBufferUsageFlags2 usage = 0u;
    if (set == nullptr || !set->footprint(footprint) ||
        !bound_buffers_.binding(number(commandBuffer), index, address, usage))
        return false;
    const uint64_t room = addresses_.room_after(owning_device(number(commandBuffer)), address);
    return state_of(commandBuffer).descriptor_placement(offset, footprint, room, usage);
}

bool VulkanBackend::samplers_admitted(VkPipelineLayout layout, const void *next, uint32_t set)
{
    AV_SCOPE("VulkanBackend::samplers_admitted");
    if (set_layout_in(layout, next, set) != nullptr) return true;
    return refuse_addresses(samplers_refused);
}

void VulkanBackend::on_vkCmdBindDescriptorSets(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint,
                                               VkPipelineLayout layout, uint32_t firstSet, uint32_t descriptorSetCount,
                                               const VkDescriptorSet *pDescriptorSets, uint32_t dynamicOffsetCount,
                                               const uint32_t *pDynamicOffsets)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindDescriptorSets");
    if (!sets_admitted(layout, nullptr, firstSet, pDescriptorSets, descriptorSetCount, dynamicOffsetCount, pDynamicOffsets))
        return;
    RealVulkanDispatch::on_vkCmdBindDescriptorSets(commandBuffer, pipelineBindPoint, layout, firstSet, descriptorSetCount,
                                                   pDescriptorSets, dynamicOffsetCount, pDynamicOffsets);
}

void VulkanBackend::on_vkCmdBindDescriptorSets2KHR(VkCommandBuffer commandBuffer,
                                                   const VkBindDescriptorSetsInfo *pBindDescriptorSetsInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindDescriptorSets2KHR");
    const VkBindDescriptorSetsInfo &bind = *pBindDescriptorSetsInfo;
    if (!sets_admitted(bind.layout, bind.pNext, bind.firstSet, bind.pDescriptorSets, bind.descriptorSetCount,
                       bind.dynamicOffsetCount, bind.pDynamicOffsets))
        return;
    RealVulkanDispatch::on_vkCmdBindDescriptorSets2KHR(commandBuffer, pBindDescriptorSetsInfo);
}

void VulkanBackend::on_vkCmdBindVertexBuffers(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount,
                                              const VkBuffer *pBuffers, const VkDeviceSize *pOffsets)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindVertexBuffers");
    if (!state_of(commandBuffer).vertex_buffers(firstBinding, bindingCount)) {
        refuse_addresses(vertex_refused);
        return;
    }
    if (!ranges_.vertices(bindingCount, pBuffers, pOffsets, nullptr)) {
        refuse_addresses(bound_bytes_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBindVertexBuffers(commandBuffer, firstBinding, bindingCount, pBuffers, pOffsets);
}

void VulkanBackend::on_vkCmdBindVertexBuffers2(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount,
                                               const VkBuffer *pBuffers, const VkDeviceSize *pOffsets,
                                               const VkDeviceSize *pSizes, const VkDeviceSize *pStrides)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindVertexBuffers2");
    if (!state_of(commandBuffer).vertex_buffers(firstBinding, bindingCount)) {
        refuse_addresses(vertex_refused);
        return;
    }
    if (!ranges_.vertices(bindingCount, pBuffers, pOffsets, pSizes)) {
        refuse_addresses(bound_bytes_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBindVertexBuffers2(commandBuffer, firstBinding, bindingCount, pBuffers, pOffsets, pSizes,
                                                   pStrides);
}

void VulkanBackend::on_vkCmdBindVertexBuffers2EXT(VkCommandBuffer commandBuffer, uint32_t firstBinding,
                                                  uint32_t bindingCount, const VkBuffer *pBuffers,
                                                  const VkDeviceSize *pOffsets, const VkDeviceSize *pSizes,
                                                  const VkDeviceSize *pStrides)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindVertexBuffers2EXT");
    if (!state_of(commandBuffer).vertex_buffers(firstBinding, bindingCount)) {
        refuse_addresses(vertex_refused);
        return;
    }
    if (!ranges_.vertices(bindingCount, pBuffers, pOffsets, pSizes)) {
        refuse_addresses(bound_bytes_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBindVertexBuffers2EXT(commandBuffer, firstBinding, bindingCount, pBuffers, pOffsets,
                                                      pSizes, pStrides);
}

void VulkanBackend::on_vkCmdBindTransformFeedbackBuffersEXT(VkCommandBuffer commandBuffer, uint32_t firstBinding,
                                                            uint32_t bindingCount, const VkBuffer *pBuffers,
                                                            const VkDeviceSize *pOffsets, const VkDeviceSize *pSizes)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindTransformFeedbackBuffersEXT");
    if (!state_of(commandBuffer).feedback_buffers(firstBinding, bindingCount)) {
        refuse_addresses(feedback_refused);
        return;
    }
    if (!ranges_.feedback(bindingCount, pBuffers, pOffsets, pSizes)) {
        refuse_addresses(bound_bytes_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBindTransformFeedbackBuffersEXT(commandBuffer, firstBinding, bindingCount, pBuffers,
                                                                pOffsets, pSizes);
}

void VulkanBackend::on_vkCmdBeginTransformFeedbackEXT(VkCommandBuffer commandBuffer, uint32_t firstCounterBuffer,
                                                      uint32_t counterBufferCount, const VkBuffer *pCounterBuffers,
                                                      const VkDeviceSize *pCounterBufferOffsets)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginTransformFeedbackEXT");
    if (!state_of(commandBuffer).feedback_buffers(firstCounterBuffer, counterBufferCount)) {
        refuse_addresses(feedback_refused);
        return;
    }
    if (!ranges_.counters(counterBufferCount, pCounterBuffers, pCounterBufferOffsets)) {
        refuse_addresses(bound_bytes_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdBeginTransformFeedbackEXT(commandBuffer, firstCounterBuffer, counterBufferCount,
                                                          pCounterBuffers, pCounterBufferOffsets);
}

void VulkanBackend::on_vkCmdEndTransformFeedbackEXT(VkCommandBuffer commandBuffer, uint32_t firstCounterBuffer,
                                                    uint32_t counterBufferCount, const VkBuffer *pCounterBuffers,
                                                    const VkDeviceSize *pCounterBufferOffsets)
{
    AV_SCOPE("VulkanBackend::on_vkCmdEndTransformFeedbackEXT");
    if (!state_of(commandBuffer).feedback_buffers(firstCounterBuffer, counterBufferCount)) {
        refuse_addresses(feedback_refused);
        return;
    }
    if (!ranges_.counters(counterBufferCount, pCounterBuffers, pCounterBufferOffsets)) {
        refuse_addresses(bound_bytes_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdEndTransformFeedbackEXT(commandBuffer, firstCounterBuffer, counterBufferCount,
                                                        pCounterBuffers, pCounterBufferOffsets);
}

void VulkanBackend::on_vkCmdSetDescriptorBufferOffsetsEXT(VkCommandBuffer commandBuffer,
                                                          VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout,
                                                          uint32_t firstSet, uint32_t setCount,
                                                          const uint32_t *pBufferIndices, const VkDeviceSize *pOffsets)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetDescriptorBufferOffsetsEXT");
    if (!offsets_admitted(commandBuffer, layout, nullptr, firstSet, setCount, pBufferIndices, pOffsets)) return;
    RealVulkanDispatch::on_vkCmdSetDescriptorBufferOffsetsEXT(commandBuffer, pipelineBindPoint, layout, firstSet, setCount,
                                                              pBufferIndices, pOffsets);
}

void VulkanBackend::on_vkCmdSetDescriptorBufferOffsets2EXT(
    VkCommandBuffer commandBuffer, const VkSetDescriptorBufferOffsetsInfoEXT *pSetDescriptorBufferOffsetsInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetDescriptorBufferOffsets2EXT");
    const VkSetDescriptorBufferOffsetsInfoEXT &set = *pSetDescriptorBufferOffsetsInfo;
    if (!offsets_admitted(commandBuffer, set.layout, set.pNext, set.firstSet, set.setCount, set.pBufferIndices,
                          set.pOffsets))
        return;
    RealVulkanDispatch::on_vkCmdSetDescriptorBufferOffsets2EXT(commandBuffer, pSetDescriptorBufferOffsetsInfo);
}

void VulkanBackend::on_vkCmdBindDescriptorBufferEmbeddedSamplersEXT(VkCommandBuffer commandBuffer,
                                                                    VkPipelineBindPoint pipelineBindPoint,
                                                                    VkPipelineLayout layout, uint32_t set)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindDescriptorBufferEmbeddedSamplersEXT");
    if (!samplers_admitted(layout, nullptr, set)) return;
    RealVulkanDispatch::on_vkCmdBindDescriptorBufferEmbeddedSamplersEXT(commandBuffer, pipelineBindPoint, layout, set);
}

void VulkanBackend::on_vkCmdBindDescriptorBufferEmbeddedSamplers2EXT(
    VkCommandBuffer commandBuffer, const VkBindDescriptorBufferEmbeddedSamplersInfoEXT *pBindDescriptorBufferEmbeddedSamplersInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindDescriptorBufferEmbeddedSamplers2EXT");
    const VkBindDescriptorBufferEmbeddedSamplersInfoEXT &bind = *pBindDescriptorBufferEmbeddedSamplersInfo;
    if (!samplers_admitted(bind.layout, bind.pNext, bind.set)) return;
    RealVulkanDispatch::on_vkCmdBindDescriptorBufferEmbeddedSamplers2EXT(commandBuffer,
                                                                         pBindDescriptorBufferEmbeddedSamplersInfo);
}

}
