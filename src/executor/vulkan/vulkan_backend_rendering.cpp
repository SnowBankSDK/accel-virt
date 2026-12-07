#include "executor/vulkan/vulkan_backend.hpp"

#include "core/log/driver_log.hpp"
#include "core/trace/function_scope.hpp"

namespace av {

namespace {

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

}

VkResult VulkanBackend::pass_verdict(bool fits, VkRenderPass *pRenderPass)
{
    AV_SCOPE("VulkanBackend::pass_verdict");
    if (fits) return VK_SUCCESS;
    lines_.write("a render pass names attachments or subpasses it does not have, or more colour attachments than the "
                 "device has; refused");
    *pRenderPass = VK_NULL_HANDLE;
    return VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VulkanBackend::on_vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo *pCreateInfo,
                                              const VkAllocationCallbacks *, VkRenderPass *pRenderPass)
{
    AV_SCOPE("VulkanBackend::on_vkCreateRenderPass");
    learn_limits(number(device));
    const VkResult verdict = pass_verdict(state_bounds_.render_pass(*pCreateInfo), pRenderPass);
    if (verdict != VK_SUCCESS) return verdict;
    return RealVulkanDispatch::on_vkCreateRenderPass(device, pCreateInfo, nullptr, pRenderPass);
}

VkResult VulkanBackend::on_vkCreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2 *pCreateInfo,
                                               const VkAllocationCallbacks *, VkRenderPass *pRenderPass)
{
    AV_SCOPE("VulkanBackend::on_vkCreateRenderPass2");
    learn_limits(number(device));
    const VkResult verdict = pass_verdict(state_bounds_.render_pass(*pCreateInfo), pRenderPass);
    if (verdict != VK_SUCCESS) return verdict;
    return RealVulkanDispatch::on_vkCreateRenderPass2(device, pCreateInfo, nullptr, pRenderPass);
}

VkResult VulkanBackend::on_vkCreateRenderPass2KHR(VkDevice device, const VkRenderPassCreateInfo2 *pCreateInfo,
                                                  const VkAllocationCallbacks *, VkRenderPass *pRenderPass)
{
    AV_SCOPE("VulkanBackend::on_vkCreateRenderPass2KHR");
    learn_limits(number(device));
    const VkResult verdict = pass_verdict(state_bounds_.render_pass(*pCreateInfo), pRenderPass);
    if (verdict != VK_SUCCESS) return verdict;
    return RealVulkanDispatch::on_vkCreateRenderPass2KHR(device, pCreateInfo, nullptr, pRenderPass);
}

void VulkanBackend::on_vkCmdBeginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo *pRenderingInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginRendering");
    if (pRenderingInfo == nullptr || !state_of(commandBuffer).rendering(*pRenderingInfo)) {
        refuse_addresses("a rendering names more colour attachments than the device has; refused");
        return;
    }
    RealVulkanDispatch::on_vkCmdBeginRendering(commandBuffer, pRenderingInfo);
}

void VulkanBackend::on_vkCmdBeginRenderingKHR(VkCommandBuffer commandBuffer, const VkRenderingInfo *pRenderingInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginRenderingKHR");
    if (pRenderingInfo == nullptr || !state_of(commandBuffer).rendering(*pRenderingInfo)) {
        refuse_addresses("a rendering names more colour attachments than the device has; refused");
        return;
    }
    RealVulkanDispatch::on_vkCmdBeginRenderingKHR(commandBuffer, pRenderingInfo);
}

void VulkanBackend::on_vkCmdClearAttachments(VkCommandBuffer commandBuffer, uint32_t attachmentCount,
                                             const VkClearAttachment *pAttachments, uint32_t rectCount,
                                             const VkClearRect *pRects)
{
    AV_SCOPE("VulkanBackend::on_vkCmdClearAttachments");
    if (!state_of(commandBuffer).clears(pAttachments, attachmentCount)) {
        refuse_addresses("an attachment clear names a colour attachment past the device's colour attachments; refused");
        return;
    }
    RealVulkanDispatch::on_vkCmdClearAttachments(commandBuffer, attachmentCount, pAttachments, rectCount, pRects);
}

}
