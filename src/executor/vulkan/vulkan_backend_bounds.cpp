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

VkResult VulkanBackend::on_vkCreateQueryPool(VkDevice device, const VkQueryPoolCreateInfo *pCreateInfo,
                                             const VkAllocationCallbacks *, VkQueryPool *pQueryPool)
{
    AV_SCOPE("VulkanBackend::on_vkCreateQueryPool");
    const VkResult made = RealVulkanDispatch::on_vkCreateQueryPool(device, pCreateInfo, nullptr, pQueryPool);
    if (made != VK_SUCCESS || query_pools_.take(number(*pQueryPool), number(device), *pCreateInfo) == Status::ok) return made;
    RealVulkanDispatch::on_vkDestroyQueryPool(device, *pQueryPool, nullptr);
    *pQueryPool = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::on_vkGetQueryPoolResults(VkDevice device, VkQueryPool queryPool, uint32_t firstQuery,
                                                 uint32_t queryCount, size_t dataSize, void *pData, VkDeviceSize stride,
                                                 VkQueryResultFlags flags)
{
    AV_SCOPE("VulkanBackend::on_vkGetQueryPoolResults");
    if (!query_pools_.results_fit(number(queryPool), firstQuery, queryCount, dataSize, stride, flags)) {
        refuse_addresses("a query result read names queries outside its pool or more bytes than its buffer holds");
        return VK_ERROR_DEVICE_LOST;
    }
    // The guest's driver waits by polling; a wait here could hold this thread on a query that is never submitted.
    return RealVulkanDispatch::on_vkGetQueryPoolResults(device, queryPool, firstQuery, queryCount, dataSize, pData, stride,
                                                        flags & ~VkQueryResultFlags{VK_QUERY_RESULT_WAIT_BIT});
}

void VulkanBackend::on_vkResetQueryPool(VkDevice device, VkQueryPool queryPool, uint32_t firstQuery, uint32_t queryCount)
{
    AV_SCOPE("VulkanBackend::on_vkResetQueryPool");
    if (!query_pools_.covers(number(queryPool), firstQuery, queryCount)) {
        refuse_addresses("a host query reset names queries outside its pool");
        return;
    }
    RealVulkanDispatch::on_vkResetQueryPool(device, queryPool, firstQuery, queryCount);
}

}
