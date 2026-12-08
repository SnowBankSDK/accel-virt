#include "executor/vulkan/vulkan_backend.hpp"

#include "core/log/driver_log.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/host_lifecycle_gate.hpp"

namespace av {

namespace {

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

// A VkPipelineCreateFlags2CreateInfoKHR in the chain replaces the create info's own flags (VK_KHR_maintenance5).
template <typename Create>
VulkanPipelineKind made_as(const Create &create, VulkanPipelineKind library, VulkanPipelineKind whole)
{
    AV_SCOPE("made_as");
    for (auto *link = static_cast<const VkBaseInStructure *>(create.pNext); link != nullptr; link = link->pNext) {
        if (link->sType != VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO_KHR) continue;
        const VkPipelineCreateFlags2KHR flags = reinterpret_cast<const VkPipelineCreateFlags2CreateInfoKHR *>(link)->flags;
        return (flags & VK_PIPELINE_CREATE_2_LIBRARY_BIT_KHR) != 0u ? library : whole;
    }
    return (create.flags & VK_PIPELINE_CREATE_LIBRARY_BIT_KHR) != 0u ? library : whole;
}

const VkPipelineLibraryCreateInfoKHR *libraries_chained(const void *next)
{
    AV_SCOPE("libraries_chained");
    for (auto *link = static_cast<const VkBaseInStructure *>(next); link != nullptr; link = link->pNext)
        if (link->sType == VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR)
            return reinterpret_cast<const VkPipelineLibraryCreateInfoKHR *>(link);
    return nullptr;
}

}

VkResult VulkanBackend::shader_verdict(VkDevice device, const uint32_t *code, size_t bytes)
{
    AV_SCOPE("VulkanBackend::shader_verdict");
    switch (spirv_.check(code, bytes)) {
    case SpirvValidator::Verdict::valid: return VK_SUCCESS;
    case SpirvValidator::Verdict::unavailable: return VK_ERROR_OUT_OF_HOST_MEMORY;
    case SpirvValidator::Verdict::invalid: break;
    }
    const GuestDevice *const owner = device_of(reinterpret_cast<uint64_t>(device));
    return owner != nullptr ? owner->shader_refusal() : VK_ERROR_UNKNOWN;
}

VkResult VulkanBackend::stage_verdicts(VkDevice device, const VkPipelineShaderStageCreateInfo *stages, uint32_t count)
{
    AV_SCOPE("VulkanBackend::stage_verdicts");
    for (uint32_t at = 0u; at < count; at++) {
        const VkResult special = specialization_verdict(device, stages[at].pSpecializationInfo);
        if (special != VK_SUCCESS) return special;
        for (auto *link = static_cast<const VkBaseInStructure *>(stages[at].pNext); link != nullptr; link = link->pNext) {
            if (link->sType != VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO) continue;
            const auto *const module = reinterpret_cast<const VkShaderModuleCreateInfo *>(link);
            const VkResult verdict = shader_verdict(device, module->pCode, module->codeSize);
            if (verdict != VK_SUCCESS) return verdict;
        }
    }
    return VK_SUCCESS;
}

VkResult VulkanBackend::graphics_verdict(VkDevice device, const VkGraphicsPipelineCreateInfo &create)
{
    AV_SCOPE("VulkanBackend::graphics_verdict");
    const VkResult linked = library_verdict(libraries_chained(create.pNext), VulkanPipelineKind::graphics_library);
    if (linked != VK_SUCCESS) return linked;
    const VkResult stages = stage_verdicts(device, create.pStages, create.stageCount);
    if (stages != VK_SUCCESS) return stages;
    learn_limits(reinterpret_cast<uint64_t>(device));
    // The driver reads the pipeline's rendering state from the subpass it names without looking
    // (vk_get_pipeline_rendering_create_info).
    if (create.renderPass != VK_NULL_HANDLE && !passes_.has_subpass(number(create.renderPass), create.subpass)) {
        lines_.write("a graphics pipeline names a subpass its render pass does not have; refused");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (state_bounds_.graphics(create)) return VK_SUCCESS;
    lines_.write("a graphics pipeline's state names bindings, locations, viewports or attachments past the device's "
                 "limits, or leaves out an array it uses; refused");
    return VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VulkanBackend::ray_tracing_verdict(VkDevice device, const VkRayTracingPipelineCreateInfoKHR &create)
{
    AV_SCOPE("VulkanBackend::ray_tracing_verdict");
    const VkResult linked = library_verdict(create.pLibraryInfo, VulkanPipelineKind::ray_tracing_library);
    if (linked != VK_SUCCESS) return linked;
    return stage_verdicts(device, create.pStages, create.stageCount);
}

// The driver takes each linked pipeline as a library of its own pipeline's kind without looking at what it is
// (VUID-VkPipelineLibraryCreateInfoKHR-pLibraries-03381, VUID-VkGraphicsPipelineCreateInfo-pLibraries-06627).
VkResult VulkanBackend::library_verdict(const VkPipelineLibraryCreateInfoKHR *linked, VulkanPipelineKind kind)
{
    AV_SCOPE("VulkanBackend::library_verdict");
    for (uint32_t at = 0u; linked != nullptr && at < linked->libraryCount; at++) {
        if (pipeline_is(linked->pLibraries[at], kind)) continue;
        lines_.write("a pipeline links a pipeline that was not made as a library of its own kind; refused");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    return VK_SUCCESS;
}

// A graphics pipeline runs the stages it names and those of the libraries it links; one made from binaries runs the
// stages of its binaries, and the driver then ignores what its stages name.
VkShaderStageFlags VulkanBackend::graphics_stages(const VkGraphicsPipelineCreateInfo &create) const
{
    AV_SCOPE("VulkanBackend::graphics_stages");
    VkShaderStageFlags stages = 0u;
    const VkPipelineLibraryCreateInfoKHR *const linked = libraries_chained(create.pNext);
    for (uint32_t at = 0u; linked != nullptr && at < linked->libraryCount; at++)
        stages |= stages_of(vkproto::HandleKind::pipeline, number(linked->pLibraries[at]));
    for (auto *link = static_cast<const VkBaseInStructure *>(create.pNext); link != nullptr; link = link->pNext) {
        if (link->sType != VK_STRUCTURE_TYPE_PIPELINE_BINARY_INFO_KHR) continue;
        const auto *const binaries = reinterpret_cast<const VkPipelineBinaryInfoKHR *>(link);
        if (binaries->binaryCount == 0u) continue;
        for (uint32_t at = 0u; binaries->pPipelineBinaries != nullptr && at < binaries->binaryCount; at++)
            stages |= stages_of(vkproto::HandleKind::pipeline_binary_khr, number(binaries->pPipelineBinaries[at]));
        return stages;
    }
    for (uint32_t at = 0u; create.pStages != nullptr && at < create.stageCount; at++) stages |= create.pStages[at].stage;
    return stages;
}

VkResult VulkanBackend::on_vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo *pCreateInfo,
                                                const VkAllocationCallbacks *, VkShaderModule *pShaderModule)
{
    AV_SCOPE("VulkanBackend::on_vkCreateShaderModule");
    const VkResult verdict = shader_verdict(device, pCreateInfo->pCode, pCreateInfo->codeSize);
    if (verdict == VK_SUCCESS) return RealVulkanDispatch::on_vkCreateShaderModule(device, pCreateInfo, nullptr, pShaderModule);
    *pShaderModule = VK_NULL_HANDLE;
    return verdict;
}

VkResult VulkanBackend::on_vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache pipelineCache,
                                                     uint32_t createInfoCount,
                                                     const VkGraphicsPipelineCreateInfo *pCreateInfos,
                                                     const VkAllocationCallbacks *, VkPipeline *pPipelines)
{
    AV_SCOPE("VulkanBackend::on_vkCreateGraphicsPipelines");
    for (uint32_t at = 0u; at < createInfoCount; at++) {
        const VkResult verdict = graphics_verdict(device, pCreateInfos[at]);
        if (verdict == VK_SUCCESS) continue;
        for (uint32_t clear = 0u; clear < createInfoCount; clear++) pPipelines[clear] = VK_NULL_HANDLE;
        return verdict;
    }
    const VkResult made = RealVulkanDispatch::on_vkCreateGraphicsPipelines(device, pipelineCache, createInfoCount,
                                                                           pCreateInfos, nullptr, pPipelines);
    if (made < 0) return made;
    made_through(number(device));
    for (uint32_t at = 0u; at < createInfoCount; at++)
        keep_with(vkproto::HandleKind::pipeline, number(pPipelines[at]),
                  static_cast<uint64_t>(
                      made_as(pCreateInfos[at], VulkanPipelineKind::graphics_library, VulkanPipelineKind::graphics)) |
                      uint64_t{graphics_stages(pCreateInfos[at])} << pipeline_stages_shift);
    return made;
}

VkResult VulkanBackend::on_vkCreateComputePipelines(VkDevice device, VkPipelineCache pipelineCache,
                                                    uint32_t createInfoCount,
                                                    const VkComputePipelineCreateInfo *pCreateInfos,
                                                    const VkAllocationCallbacks *, VkPipeline *pPipelines)
{
    AV_SCOPE("VulkanBackend::on_vkCreateComputePipelines");
    for (uint32_t at = 0u; at < createInfoCount; at++) {
        const VkResult verdict = stage_verdicts(device, &pCreateInfos[at].stage, 1u);
        if (verdict == VK_SUCCESS) continue;
        for (uint32_t clear = 0u; clear < createInfoCount; clear++) pPipelines[clear] = VK_NULL_HANDLE;
        return verdict;
    }
    const VkResult made = RealVulkanDispatch::on_vkCreateComputePipelines(device, pipelineCache, createInfoCount,
                                                                          pCreateInfos, nullptr, pPipelines);
    if (made < 0) return made;
    made_through(number(device));
    for (uint32_t at = 0u; at < createInfoCount; at++)
        keep_with(vkproto::HandleKind::pipeline, number(pPipelines[at]),
                  static_cast<uint64_t>(VulkanPipelineKind::compute) |
                      uint64_t{VK_SHADER_STAGE_COMPUTE_BIT} << pipeline_stages_shift);
    return made;
}

VkResult VulkanBackend::on_vkCreateRayTracingPipelinesKHR(VkDevice device, VkDeferredOperationKHR deferredOperation,
                                                          VkPipelineCache pipelineCache, uint32_t createInfoCount,
                                                          const VkRayTracingPipelineCreateInfoKHR *pCreateInfos,
                                                          const VkAllocationCallbacks *, VkPipeline *pPipelines)
{
    AV_SCOPE("VulkanBackend::on_vkCreateRayTracingPipelinesKHR");
    for (uint32_t at = 0u; at < createInfoCount; at++) {
        const VkResult verdict = ray_tracing_verdict(device, pCreateInfos[at]);
        if (verdict == VK_SUCCESS) continue;
        for (uint32_t clear = 0u; clear < createInfoCount; clear++) pPipelines[clear] = VK_NULL_HANDLE;
        return verdict;
    }
    const HostLifecycleShare share(lifecycle_);
    if (!share.held()) {
        for (uint32_t clear = 0u; clear < createInfoCount; clear++) pPipelines[clear] = VK_NULL_HANDLE;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    // pCreateInfos and pPipelines live in this command's decode arena, so the driver must not finish the
    // creation later, on a join; it is made now and answered as not deferred.
    const VkResult made = RealVulkanDispatch::on_vkCreateRayTracingPipelinesKHR(device, VK_NULL_HANDLE, pipelineCache,
                                                                                createInfoCount, pCreateInfos, nullptr,
                                                                                pPipelines);
    const VkResult kept = keep_groups(device, deferredOperation != VK_NULL_HANDLE, made, createInfoCount, pCreateInfos,
                                      pPipelines);
    if (kept < 0) return kept;
    made_through(number(device));
    for (uint32_t at = 0u; at < createInfoCount; at++)
        keep_with(vkproto::HandleKind::pipeline, number(pPipelines[at]),
                  static_cast<uint64_t>(made_as(pCreateInfos[at], VulkanPipelineKind::ray_tracing_library,
                                                VulkanPipelineKind::ray_tracing)));
    return kept;
}

VkResult VulkanBackend::on_vkDeferredOperationJoinKHR(VkDevice device, VkDeferredOperationKHR operation)
{
    AV_SCOPE("VulkanBackend::on_vkDeferredOperationJoinKHR");
    const HostLifecycleShare share(lifecycle_);
    if (!share.held()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    return RealVulkanDispatch::on_vkDeferredOperationJoinKHR(device, operation);
}

}
