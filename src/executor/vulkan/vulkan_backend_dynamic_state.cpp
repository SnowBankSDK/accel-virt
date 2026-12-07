#include "executor/vulkan/vulkan_backend.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr const char *viewports_refused = "a viewport or scissor range runs past the device's viewports; refused";
constexpr const char *attachments_refused = "a colour attachment range runs past the device's colour attachments; refused";

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

}

const PipelineStateBounds &VulkanBackend::state_of(VkCommandBuffer commandBuffer)
{
    AV_SCOPE("VulkanBackend::state_of");
    learn_limits(owning_device(number(commandBuffer)));
    return state_bounds_;
}

void VulkanBackend::on_vkCmdSetViewport(VkCommandBuffer commandBuffer, uint32_t firstViewport, uint32_t viewportCount,
                                        const VkViewport *pViewports)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetViewport");
    if (!state_of(commandBuffer).viewports(firstViewport, viewportCount)) {
        refuse_addresses(viewports_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetViewport(commandBuffer, firstViewport, viewportCount, pViewports);
}

void VulkanBackend::on_vkCmdSetScissor(VkCommandBuffer commandBuffer, uint32_t firstScissor, uint32_t scissorCount,
                                       const VkRect2D *pScissors)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetScissor");
    if (!state_of(commandBuffer).viewports(firstScissor, scissorCount)) {
        refuse_addresses(viewports_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetScissor(commandBuffer, firstScissor, scissorCount, pScissors);
}

void VulkanBackend::on_vkCmdSetViewportWithCount(VkCommandBuffer commandBuffer, uint32_t viewportCount,
                                                 const VkViewport *pViewports)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetViewportWithCount");
    if (!state_of(commandBuffer).viewports(0u, viewportCount)) {
        refuse_addresses(viewports_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetViewportWithCount(commandBuffer, viewportCount, pViewports);
}

void VulkanBackend::on_vkCmdSetViewportWithCountEXT(VkCommandBuffer commandBuffer, uint32_t viewportCount,
                                                    const VkViewport *pViewports)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetViewportWithCountEXT");
    if (!state_of(commandBuffer).viewports(0u, viewportCount)) {
        refuse_addresses(viewports_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetViewportWithCountEXT(commandBuffer, viewportCount, pViewports);
}

void VulkanBackend::on_vkCmdSetScissorWithCount(VkCommandBuffer commandBuffer, uint32_t scissorCount,
                                                const VkRect2D *pScissors)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetScissorWithCount");
    if (!state_of(commandBuffer).viewports(0u, scissorCount)) {
        refuse_addresses(viewports_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetScissorWithCount(commandBuffer, scissorCount, pScissors);
}

void VulkanBackend::on_vkCmdSetScissorWithCountEXT(VkCommandBuffer commandBuffer, uint32_t scissorCount,
                                                   const VkRect2D *pScissors)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetScissorWithCountEXT");
    if (!state_of(commandBuffer).viewports(0u, scissorCount)) {
        refuse_addresses(viewports_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetScissorWithCountEXT(commandBuffer, scissorCount, pScissors);
}

void VulkanBackend::on_vkCmdSetVertexInputEXT(VkCommandBuffer commandBuffer, uint32_t vertexBindingDescriptionCount,
                                              const VkVertexInputBindingDescription2EXT *pVertexBindingDescriptions,
                                              uint32_t vertexAttributeDescriptionCount,
                                              const VkVertexInputAttributeDescription2EXT *pVertexAttributeDescriptions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetVertexInputEXT");
    if (!state_of(commandBuffer).vertex_input(pVertexBindingDescriptions, vertexBindingDescriptionCount,
                                              pVertexAttributeDescriptions, vertexAttributeDescriptionCount)) {
        refuse_addresses("a vertex input names a binding or location past the device's limits; refused");
        return;
    }
    RealVulkanDispatch::on_vkCmdSetVertexInputEXT(commandBuffer, vertexBindingDescriptionCount, pVertexBindingDescriptions,
                                                  vertexAttributeDescriptionCount, pVertexAttributeDescriptions);
}

void VulkanBackend::on_vkCmdSetSampleLocationsEXT(VkCommandBuffer commandBuffer,
                                                  const VkSampleLocationsInfoEXT *pSampleLocationsInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetSampleLocationsEXT");
    if (pSampleLocationsInfo == nullptr || !state_of(commandBuffer).sample_locations(*pSampleLocationsInfo)) {
        refuse_addresses("sample locations whose count is not their grid of a sample count the device offers; refused");
        return;
    }
    RealVulkanDispatch::on_vkCmdSetSampleLocationsEXT(commandBuffer, pSampleLocationsInfo);
}

void VulkanBackend::on_vkCmdSetColorBlendEnableEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment,
                                                   uint32_t attachmentCount, const VkBool32 *pColorBlendEnables)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetColorBlendEnableEXT");
    if (!state_of(commandBuffer).attachments(firstAttachment, attachmentCount)) {
        refuse_addresses(attachments_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetColorBlendEnableEXT(commandBuffer, firstAttachment, attachmentCount, pColorBlendEnables);
}

void VulkanBackend::on_vkCmdSetColorBlendEquationEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment,
                                                     uint32_t attachmentCount,
                                                     const VkColorBlendEquationEXT *pColorBlendEquations)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetColorBlendEquationEXT");
    if (!state_of(commandBuffer).attachments(firstAttachment, attachmentCount)) {
        refuse_addresses(attachments_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetColorBlendEquationEXT(commandBuffer, firstAttachment, attachmentCount,
                                                         pColorBlendEquations);
}

void VulkanBackend::on_vkCmdSetColorWriteMaskEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment,
                                                 uint32_t attachmentCount, const VkColorComponentFlags *pColorWriteMasks)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetColorWriteMaskEXT");
    if (!state_of(commandBuffer).attachments(firstAttachment, attachmentCount)) {
        refuse_addresses(attachments_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetColorWriteMaskEXT(commandBuffer, firstAttachment, attachmentCount, pColorWriteMasks);
}

void VulkanBackend::on_vkCmdSetColorBlendAdvancedEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment,
                                                     uint32_t attachmentCount,
                                                     const VkColorBlendAdvancedEXT *pColorBlendAdvanced)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetColorBlendAdvancedEXT");
    if (!state_of(commandBuffer).attachments(firstAttachment, attachmentCount)) {
        refuse_addresses(attachments_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetColorBlendAdvancedEXT(commandBuffer, firstAttachment, attachmentCount,
                                                         pColorBlendAdvanced);
}

void VulkanBackend::on_vkCmdSetColorWriteEnableEXT(VkCommandBuffer commandBuffer, uint32_t attachmentCount,
                                                   const VkBool32 *pColorWriteEnables)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetColorWriteEnableEXT");
    if (!state_of(commandBuffer).attachments(0u, attachmentCount)) {
        refuse_addresses(attachments_refused);
        return;
    }
    RealVulkanDispatch::on_vkCmdSetColorWriteEnableEXT(commandBuffer, attachmentCount, pColorWriteEnables);
}

void VulkanBackend::on_vkCmdSetRenderingAttachmentLocationsKHR(VkCommandBuffer commandBuffer,
                                                               const VkRenderingAttachmentLocationInfo *pLocationInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetRenderingAttachmentLocationsKHR");
    if (pLocationInfo == nullptr || !state_of(commandBuffer).attachment_locations(*pLocationInfo)) {
        refuse_addresses("attachment locations past the device's colour attachments; refused");
        return;
    }
    RealVulkanDispatch::on_vkCmdSetRenderingAttachmentLocationsKHR(commandBuffer, pLocationInfo);
}

void VulkanBackend::on_vkCmdSetRenderingInputAttachmentIndicesKHR(
    VkCommandBuffer commandBuffer, const VkRenderingInputAttachmentIndexInfo *pInputAttachmentIndexInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetRenderingInputAttachmentIndicesKHR");
    if (pInputAttachmentIndexInfo == nullptr || !state_of(commandBuffer).input_indices(*pInputAttachmentIndexInfo)) {
        refuse_addresses("input attachment indices for more colour attachments than the device has; refused");
        return;
    }
    RealVulkanDispatch::on_vkCmdSetRenderingInputAttachmentIndicesKHR(commandBuffer, pInputAttachmentIndexInfo);
}

}
