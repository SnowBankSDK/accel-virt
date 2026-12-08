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

constexpr size_t   most_descriptor_bytes = 2048u;
constexpr uint32_t most_descriptor_planes = 3u;

size_t largest_descriptor(const VkPhysicalDeviceDescriptorBufferPropertiesEXT &sizes, size_t density_map,
                          uint32_t combined_count)
{
    AV_SCOPE("largest_descriptor");
    const size_t each[] = {sizes.samplerDescriptorSize,
                           sizes.combinedImageSamplerDescriptorSize,
                           sizes.sampledImageDescriptorSize,
                           sizes.storageImageDescriptorSize,
                           sizes.uniformTexelBufferDescriptorSize,
                           sizes.robustUniformTexelBufferDescriptorSize,
                           sizes.storageTexelBufferDescriptorSize,
                           sizes.robustStorageTexelBufferDescriptorSize,
                           sizes.uniformBufferDescriptorSize,
                           sizes.robustUniformBufferDescriptorSize,
                           sizes.storageBufferDescriptorSize,
                           sizes.robustStorageBufferDescriptorSize,
                           sizes.inputAttachmentDescriptorSize,
                           sizes.accelerationStructureDescriptorSize,
                           density_map};
    size_t largest = 0u;
    for (const size_t one : each) largest = one > largest ? one : largest;
    const size_t planes = combined_count > most_descriptor_planes ? combined_count : most_descriptor_planes;
    size_t       bound = 0u;
    return __builtin_mul_overflow(largest, planes, &bound) ? 0u : bound;
}

}

void VulkanBackend::learn_limits(uint64_t device)
{
    AV_SCOPE("VulkanBackend::learn_limits");
    const auto physical = reinterpret_cast<VkPhysicalDevice>(handles_.parent_of(device));
    if (limits_learnt_ || physical == VK_NULL_HANDLE) return;
    limits_learnt_ = true;
    VkPhysicalDeviceTransformFeedbackPropertiesEXT feedback = {};
    feedback.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_PROPERTIES_EXT;
    VkPhysicalDeviceSampleLocationsPropertiesEXT locations = {};
    locations.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT;
    locations.pNext = &feedback;
    VkPhysicalDeviceMaintenance6Properties combined = {};
    combined.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_PROPERTIES;
    combined.pNext = &locations;
    VkPhysicalDeviceDescriptorBufferDensityMapPropertiesEXT density = {};
    density.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_DENSITY_MAP_PROPERTIES_EXT;
    density.pNext = &combined;
    VkPhysicalDeviceDescriptorBufferPropertiesEXT descriptors = {};
    descriptors.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_PROPERTIES_EXT;
    descriptors.pNext = &density;
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR ray = {};
    ray.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
    ray.pNext = &descriptors;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &ray;
    RealVulkanDispatch::on_vkGetPhysicalDeviceProperties2(physical, &properties);
    push_constants_.limit(properties.properties.limits.maxPushConstantsSize);
    state_bounds_.learn(properties);
    groups_.handle_size(ray.shaderGroupHandleSize);
    descriptor_bytes_ = largest_descriptor(descriptors, density.combinedImageSamplerDensityMapDescriptorSize,
                                           combined.maxCombinedImageSamplerDescriptorCount);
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
    lines_.write("a ray tracing pipeline's shader groups could not be kept: they count past 32 bits with its libraries', or "
                 "no memory; refused");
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

// The driver reads the group's entry of the pipeline as a ray tracing one, with the guest's index and whatever the
// pipeline is (VUID-vkGetRayTracingShaderGroupStackSizeKHR-group-03608); only ray tracing pipelines have groups here.
VkDeviceSize VulkanBackend::on_vkGetRayTracingShaderGroupStackSizeKHR(VkDevice device, VkPipeline pipeline, uint32_t group,
                                                                      VkShaderGroupShaderKHR groupShader)
{
    AV_SCOPE("VulkanBackend::on_vkGetRayTracingShaderGroupStackSizeKHR");
    if (!groups_.holds(number(pipeline), group)) {
        refuse_addresses("a shader group stack size names a group its pipeline does not have, or a pipeline that is not "
                         "a ray tracing one; the device is lost");
        return 0u;
    }
    return RealVulkanDispatch::on_vkGetRayTracingShaderGroupStackSizeKHR(device, pipeline, group, groupShader);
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

void VulkanBackend::descriptor_written(VkDevice device, const VkDescriptorGetInfoEXT *info, size_t dataSize,
                                       void *pDescriptor)
{
    AV_SCOPE("VulkanBackend::descriptor_written");
    learn_limits(number(device));
    if (dataSize == 0u || descriptor_bytes_ == 0u || descriptor_bytes_ > most_descriptor_bytes) {
        refuse_addresses("a descriptor was asked for into no bytes, or this device's descriptor sizes are unknown or too large");
        return;
    }
    if (dataSize >= descriptor_bytes_) {
        RealVulkanDispatch::on_vkGetDescriptorEXT(device, info, dataSize, pDescriptor);
        return;
    }
    // The driver writes a whole descriptor of the type whatever dataSize says, so a short buffer gets a copy.
    uint8_t scratch[most_descriptor_bytes] = {};
    RealVulkanDispatch::on_vkGetDescriptorEXT(device, info, dataSize, scratch);
    __builtin_memcpy(pDescriptor, scratch, dataSize);
}

bool VulkanBackend::subresource_admitted(VkImage image, const VkImageSubresource &subresource)
{
    AV_SCOPE("VulkanBackend::subresource_admitted");
    if (subresources_.admits(number(image), subresource)) return true;
    return refuse_addresses("a subresource layout names a mip level, layer or aspect its image does not have");
}

void VulkanBackend::on_vkGetImageSubresourceLayout(VkDevice device, VkImage image, const VkImageSubresource *pSubresource,
                                                   VkSubresourceLayout *pLayout)
{
    AV_SCOPE("VulkanBackend::on_vkGetImageSubresourceLayout");
    if (!subresource_admitted(image, *pSubresource)) return;
    RealVulkanDispatch::on_vkGetImageSubresourceLayout(device, image, pSubresource, pLayout);
}

void VulkanBackend::on_vkGetImageSubresourceLayout2KHR(VkDevice device, VkImage image,
                                                       const VkImageSubresource2 *pSubresource, VkSubresourceLayout2 *pLayout)
{
    AV_SCOPE("VulkanBackend::on_vkGetImageSubresourceLayout2KHR");
    if (!subresource_admitted(image, pSubresource->imageSubresource)) return;
    RealVulkanDispatch::on_vkGetImageSubresourceLayout2KHR(device, image, pSubresource, pLayout);
}

void VulkanBackend::on_vkGetImageSubresourceLayout2EXT(VkDevice device, VkImage image,
                                                       const VkImageSubresource2 *pSubresource, VkSubresourceLayout2 *pLayout)
{
    AV_SCOPE("VulkanBackend::on_vkGetImageSubresourceLayout2EXT");
    if (!subresource_admitted(image, pSubresource->imageSubresource)) return;
    RealVulkanDispatch::on_vkGetImageSubresourceLayout2EXT(device, image, pSubresource, pLayout);
}

}
