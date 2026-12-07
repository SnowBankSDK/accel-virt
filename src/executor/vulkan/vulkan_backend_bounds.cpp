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

void VulkanBackend::learn_limits(uint64_t device)
{
    AV_SCOPE("VulkanBackend::learn_limits");
    const auto physical = reinterpret_cast<VkPhysicalDevice>(handles_.parent_of(device));
    if (limits_learnt_ || physical == VK_NULL_HANDLE) return;
    limits_learnt_ = true;
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR ray = {};
    ray.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &ray;
    RealVulkanDispatch::on_vkGetPhysicalDeviceProperties2(physical, &properties);
    push_constants_.limit(properties.properties.limits.maxPushConstantsSize);
    groups_.handle_size(ray.shaderGroupHandleSize);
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

VkResult VulkanBackend::keep_groups(VkDevice device, bool deferred, VkResult made, uint32_t count,
                                    const VkRayTracingPipelineCreateInfoKHR *infos, VkPipeline *pipelines)
{
    AV_SCOPE("VulkanBackend::keep_groups");
    bool kept = true;
    for (uint32_t at = 0u; at < count && kept; at++) {
        if (pipelines[at] == VK_NULL_HANDLE) continue;
        const VkPipelineLibraryCreateInfoKHR *const libraries = infos[at].pLibraryInfo;
        kept = groups_.take(number(pipelines[at]), number(device), infos[at].groupCount,
                            libraries != nullptr ? libraries->pLibraries : nullptr,
                            libraries != nullptr ? libraries->libraryCount : 0u) == Status::ok;
    }
    if (kept) return made == VK_SUCCESS && deferred ? VK_OPERATION_NOT_DEFERRED_KHR : made;
    lines_.write("a ray tracing pipeline's shader groups could not be kept: a library this device never made, or no memory; refused");
    for (uint32_t at = 0u; at < count; at++) {
        if (pipelines[at] == VK_NULL_HANDLE) continue;
        groups_.forget(number(pipelines[at]));
        RealVulkanDispatch::on_vkDestroyPipeline(device, pipelines[at], nullptr);
        pipelines[at] = VK_NULL_HANDLE;
    }
    return VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VulkanBackend::on_vkGetRayTracingShaderGroupHandlesKHR(VkDevice device, VkPipeline pipeline, uint32_t firstGroup,
                                                                uint32_t groupCount, size_t dataSize, void *pData)
{
    AV_SCOPE("VulkanBackend::on_vkGetRayTracingShaderGroupHandlesKHR");
    learn_limits(number(device));
    if (!groups_.admits(number(pipeline), firstGroup, groupCount, dataSize)) {
        refuse_addresses("a shader group handle read names groups its pipeline does not have or more bytes than its buffer holds");
        return VK_ERROR_DEVICE_LOST;
    }
    return RealVulkanDispatch::on_vkGetRayTracingShaderGroupHandlesKHR(device, pipeline, firstGroup, groupCount, dataSize,
                                                                       pData);
}

VkResult VulkanBackend::specialization_verdict(VkDevice device, const VkSpecializationInfo *info)
{
    AV_SCOPE("VulkanBackend::specialization_verdict");
    if (specializations_.admits(info)) return VK_SUCCESS;
    lines_.write("a specialization map entry reads past its data or repeats a constant ID; refused");
    const GuestDevice *const owner = device_of(number(device));
    return owner != nullptr ? owner->shader_refusal() : VK_ERROR_UNKNOWN;
}

VkResult VulkanBackend::host_copy_verdict(VkHostImageCopyFlags flags, bool regions_fit)
{
    AV_SCOPE("VulkanBackend::host_copy_verdict");
    if (!regions_fit) {
        refuse_addresses("a host image copy names texels outside its image, or images of different shapes");
        return VK_ERROR_DEVICE_LOST;
    }
    if (flags == 0u) return VK_SUCCESS;
    // A memcpy copy moves the whole subresource in the driver's own layout, of a size the guest's blob is not made for.
    lines_.write("a host image copy asks for a whole subresource memcpy, which the executor does not carry; refused");
    return VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VulkanBackend::on_vkCopyMemoryToImageEXT(VkDevice device, const VkCopyMemoryToImageInfo *pCopyMemoryToImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCopyMemoryToImageEXT");
    const VkCopyMemoryToImageInfo &info = *pCopyMemoryToImageInfo;
    bool                           fit = true;
    for (uint32_t at = 0u; at < info.regionCount && fit; at++) {
        const VkMemoryToImageCopy &region = info.pRegions[at];
        fit = copies_.region_fits(number(info.dstImage), region.imageSubresource, region.imageOffset, region.imageExtent);
    }
    const VkResult verdict = host_copy_verdict(info.flags, fit);
    if (verdict != VK_SUCCESS) return verdict;
    return RealVulkanDispatch::on_vkCopyMemoryToImageEXT(device, pCopyMemoryToImageInfo);
}

VkResult VulkanBackend::on_vkCopyImageToMemoryEXT(VkDevice device, const VkCopyImageToMemoryInfo *pCopyImageToMemoryInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCopyImageToMemoryEXT");
    const VkCopyImageToMemoryInfo &info = *pCopyImageToMemoryInfo;
    bool                           fit = true;
    for (uint32_t at = 0u; at < info.regionCount && fit; at++) {
        const VkImageToMemoryCopy &region = info.pRegions[at];
        fit = copies_.region_fits(number(info.srcImage), region.imageSubresource, region.imageOffset, region.imageExtent);
    }
    const VkResult verdict = host_copy_verdict(info.flags, fit);
    if (verdict != VK_SUCCESS) return verdict;
    return RealVulkanDispatch::on_vkCopyImageToMemoryEXT(device, pCopyImageToMemoryInfo);
}

VkResult VulkanBackend::on_vkCopyImageToImageEXT(VkDevice device, const VkCopyImageToImageInfo *pCopyImageToImageInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCopyImageToImageEXT");
    const VkCopyImageToImageInfo &info = *pCopyImageToImageInfo;
    const uint64_t                source = number(info.srcImage);
    const uint64_t                target = number(info.dstImage);
    bool fit = info.regionCount == 0u || (info.pRegions != nullptr && copies_.same_shape(source, target));
    for (uint32_t at = 0u; at < info.regionCount && fit; at++) {
        const VkImageCopy2 &region = info.pRegions[at];
        fit = copies_.same_layers(source, region.srcSubresource, target, region.dstSubresource) &&
              copies_.region_fits(source, region.srcSubresource, region.srcOffset, region.extent) &&
              copies_.region_fits(target, region.dstSubresource, region.dstOffset, region.extent);
    }
    const VkResult verdict = host_copy_verdict(info.flags, fit);
    if (verdict != VK_SUCCESS) return verdict;
    return RealVulkanDispatch::on_vkCopyImageToImageEXT(device, pCopyImageToImageInfo);
}

}
