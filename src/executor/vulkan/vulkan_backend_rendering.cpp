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
    const VkResult made = RealVulkanDispatch::on_vkCreateRenderPass(device, pCreateInfo, nullptr, pRenderPass);
    if (made != VK_SUCCESS) return made;
    return pass_kept(device, passes_.take(number(*pRenderPass), number(device), *pCreateInfo), pRenderPass);
}

VkResult VulkanBackend::on_vkCreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2 *pCreateInfo,
                                               const VkAllocationCallbacks *, VkRenderPass *pRenderPass)
{
    AV_SCOPE("VulkanBackend::on_vkCreateRenderPass2");
    learn_limits(number(device));
    const VkResult verdict = pass_verdict(state_bounds_.render_pass(*pCreateInfo), pRenderPass);
    if (verdict != VK_SUCCESS) return verdict;
    const VkResult made = RealVulkanDispatch::on_vkCreateRenderPass2(device, pCreateInfo, nullptr, pRenderPass);
    if (made != VK_SUCCESS) return made;
    return pass_kept(device, passes_.take(number(*pRenderPass), number(device), *pCreateInfo), pRenderPass);
}

// The executor keeps each pass's subpasses to hold recorded subpass moves and query slots to them, so a pass it
// cannot keep is not handed out.
VkResult VulkanBackend::pass_kept(VkDevice device, Status kept, VkRenderPass *pRenderPass)
{
    AV_SCOPE("VulkanBackend::pass_kept");
    if (kept == Status::ok) return VK_SUCCESS;
    RealVulkanDispatch::on_vkDestroyRenderPass(device, *pRenderPass, nullptr);
    *pRenderPass = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::on_vkCreateRenderPass2KHR(VkDevice device, const VkRenderPassCreateInfo2 *pCreateInfo,
                                                  const VkAllocationCallbacks *, VkRenderPass *pRenderPass)
{
    AV_SCOPE("VulkanBackend::on_vkCreateRenderPass2KHR");
    return on_vkCreateRenderPass2(device, pCreateInfo, nullptr, pRenderPass);
}

void VulkanBackend::on_vkCmdBeginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo *pRenderingInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginRendering");
    if (pRenderingInfo == nullptr || !state_of(commandBuffer).rendering(*pRenderingInfo)) {
        refuse_addresses("a rendering names more colour attachments than the device has; refused");
        return;
    }
    if (passes_.render(number(commandBuffer), pRenderingInfo->viewMask) != Status::ok) {
        refuse_addresses("a rendering's views could not be kept; the device is lost");
        return;
    }
    RealVulkanDispatch::on_vkCmdBeginRendering(commandBuffer, pRenderingInfo);
}

void VulkanBackend::on_vkCmdBeginRenderingKHR(VkCommandBuffer commandBuffer, const VkRenderingInfo *pRenderingInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBeginRenderingKHR");
    on_vkCmdBeginRendering(commandBuffer, pRenderingInfo);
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
