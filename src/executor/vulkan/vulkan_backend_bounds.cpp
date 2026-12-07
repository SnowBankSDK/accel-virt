#include "executor/vulkan/vulkan_backend.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

}

void VulkanBackend::learn_limits(uint64_t device)
{
    AV_SCOPE("VulkanBackend::learn_limits");
    const auto physical = reinterpret_cast<VkPhysicalDevice>(handles_.parent_of(device));
    if (limits_learnt_ || physical == VK_NULL_HANDLE) return;
    limits_learnt_ = true;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    RealVulkanDispatch::on_vkGetPhysicalDeviceProperties2(physical, &properties);
    push_constants_.limit(properties.properties.limits.maxPushConstantsSize);
}

bool VulkanBackend::push_admitted(VkCommandBuffer commandBuffer, VkPipelineLayout layout, VkShaderStageFlags stages,
                                  uint32_t offset, uint32_t size)
{
    AV_SCOPE("VulkanBackend::push_admitted");
    learn_limits(owning_device(number(commandBuffer)));
    if (push_constants_.admits(number(layout), stages, offset, size)) return true;
    return refuse_addresses("a push constant range is outside its pipeline layout's ranges or the device's push constant size");
}

void VulkanBackend::on_vkCmdPushConstants(VkCommandBuffer commandBuffer, VkPipelineLayout layout,
                                          VkShaderStageFlags stageFlags, uint32_t offset, uint32_t size,
                                          const void *pValues)
{
    AV_SCOPE("VulkanBackend::on_vkCmdPushConstants");
    if (!push_admitted(commandBuffer, layout, stageFlags, offset, size)) return;
    RealVulkanDispatch::on_vkCmdPushConstants(commandBuffer, layout, stageFlags, offset, size, pValues);
}

void VulkanBackend::on_vkCmdPushConstants2KHR(VkCommandBuffer commandBuffer, const VkPushConstantsInfo *pPushConstantsInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdPushConstants2KHR");
    const VkPushConstantsInfo &info = *pPushConstantsInfo;
    if (!push_admitted(commandBuffer, info.layout, info.stageFlags, info.offset, info.size)) return;
    RealVulkanDispatch::on_vkCmdPushConstants2KHR(commandBuffer, pPushConstantsInfo);
}

}
