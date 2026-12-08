#include "executor/vulkan/vulkan_backend.hpp"

#include "core/log/driver_log.hpp"
#include "core/trace/function_scope.hpp"
#include "proto/generated/vulkan/vk_serialize.h"

namespace av {

namespace {

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

}

VkResult VulkanBackend::pipeline_verdicts(VkDevice device, const VkPipelineCreateInfoKHR *info)
{
    AV_SCOPE("VulkanBackend::pipeline_verdicts");
    if (info == nullptr) return VK_SUCCESS;
    for (auto *link = static_cast<const VkBaseInStructure *>(info->pNext); link != nullptr; link = link->pNext) {
        VkResult verdict = VK_SUCCESS;
        switch (link->sType) {
        case VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO: {
            verdict = graphics_verdict(device, *reinterpret_cast<const VkGraphicsPipelineCreateInfo *>(link));
            break;
        }
        case VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO:
            verdict = stage_verdicts(device, &reinterpret_cast<const VkComputePipelineCreateInfo *>(link)->stage, 1u);
            break;
        case VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR:
            verdict = ray_tracing_verdict(device, *reinterpret_cast<const VkRayTracingPipelineCreateInfoKHR *>(link));
            break;
        default: break;
        }
        if (verdict != VK_SUCCESS) return verdict;
    }
    return VK_SUCCESS;
}

// A layout described with a shader has no unused sets: the driver reads every set layout it names
// (radv_shader_stage_init), where a pipeline layout may leave a set to a library.
VkResult VulkanBackend::shader_layout_verdict(VkDevice device, const VkPipelineLayoutCreateInfo &create)
{
    AV_SCOPE("VulkanBackend::shader_layout_verdict");
    for (uint32_t at = 0u; at < create.setLayoutCount && create.pSetLayouts != nullptr; at++) {
        if (create.pSetLayouts[at] != VK_NULL_HANDLE) continue;
        lines_.write("a shader's layout leaves a set without a set layout; refused");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    return layout_verdict(device, create);
}

VkResult VulkanBackend::on_vkCreateShadersEXT(VkDevice device, uint32_t createInfoCount,
                                              const VkShaderCreateInfoEXT *pCreateInfos, const VkAllocationCallbacks *,
                                              VkShaderEXT *pShaders)
{
    AV_SCOPE("VulkanBackend::on_vkCreateShadersEXT");
    VkResult verdict = VK_SUCCESS;
    for (uint32_t at = 0u; at < createInfoCount && verdict == VK_SUCCESS; at++) {
        const VkShaderCreateInfoEXT &info = pCreateInfos[at];
        if (info.codeType == VK_SHADER_CODE_TYPE_SPIRV_EXT) {
            verdict = shader_verdict(device, static_cast<const uint32_t *>(info.pCode), info.codeSize);
        } else if (info.codeType == VK_SHADER_CODE_TYPE_BINARY_EXT) {
            if (!issued_.issued(IssuedBinaries::Kind::shader, info.pCode, info.codeSize)) {
                lines_.write("a shader object was given a binary this host did not hand out; refused");
                verdict = VK_INCOMPATIBLE_SHADER_BINARY_EXT;
            }
        } else {
            verdict = VK_ERROR_INITIALIZATION_FAILED;
        }
        if (verdict == VK_SUCCESS) verdict = specialization_verdict(device, info.pSpecializationInfo);
        VkPipelineLayoutCreateInfo layout = {};
        layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layout.setLayoutCount = info.setLayoutCount;
        layout.pSetLayouts = info.pSetLayouts;
        layout.pushConstantRangeCount = info.pushConstantRangeCount;
        layout.pPushConstantRanges = info.pPushConstantRanges;
        if (verdict == VK_SUCCESS) verdict = shader_layout_verdict(device, layout);
    }
    if (verdict != VK_SUCCESS) {
        for (uint32_t clear = 0u; clear < createInfoCount; clear++) pShaders[clear] = VK_NULL_HANDLE;
        return verdict;
    }
    const VkResult made = RealVulkanDispatch::on_vkCreateShadersEXT(device, createInfoCount, pCreateInfos, nullptr, pShaders);
    if (made < 0) return made;
    made_through(number(device));
    for (uint32_t at = 0u; at < createInfoCount; at++)
        keep_with(vkproto::HandleKind::shader_ext, number(pShaders[at]), vkproto::as_number(pCreateInfos[at].stage));
    return made;
}

// The driver files a bound shader object under the stage it is bound at and runs it as that stage's shader, so a
// shader object binds only at the stage it was made for (VUID-vkCmdBindShadersEXT-pShaders-08469).
void VulkanBackend::on_vkCmdBindShadersEXT(VkCommandBuffer commandBuffer, uint32_t stageCount,
                                           const VkShaderStageFlagBits *pStages, const VkShaderEXT *pShaders)
{
    AV_SCOPE("VulkanBackend::on_vkCmdBindShadersEXT");
    for (uint32_t at = 0u; pShaders != nullptr && at < stageCount; at++) {
        if (pShaders[at] == VK_NULL_HANDLE ||
            held_with(vkproto::HandleKind::shader_ext, number(pShaders[at]), vkproto::as_number(pStages[at])))
            continue;
        refuse_addresses("a shader object was bound at another stage than the one it was made for; the device is lost");
        return;
    }
    for (uint32_t at = 0u; at < stageCount; at++) {
        const uint64_t shader = pShaders != nullptr ? number(pShaders[at]) : 0u;
        if (bound_.bind_shader(number(commandBuffer), pStages[at], shader) == Status::ok) continue;
        refuse_addresses("a shader object was bound at a stage no bind point has, or the bind could not be kept; the "
                         "device is lost");
        return;
    }
    RealVulkanDispatch::on_vkCmdBindShadersEXT(commandBuffer, stageCount, pStages, pShaders);
}

VkResult VulkanBackend::on_vkGetShaderBinaryDataEXT(VkDevice device, VkShaderEXT shader, size_t *pDataSize, void *pData)
{
    AV_SCOPE("VulkanBackend::on_vkGetShaderBinaryDataEXT");
    const VkResult result = RealVulkanDispatch::on_vkGetShaderBinaryDataEXT(device, shader, pDataSize, pData);
    if (result == VK_SUCCESS && pData != nullptr) issued_.issue(IssuedBinaries::Kind::shader, pData, *pDataSize);
    return result;
}

void VulkanBackend::on_vkDestroyShaderEXT(VkDevice device, VkShaderEXT shader, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyShaderEXT");
    guard_.destroy(VulkanDestroyKind::shader, number(device), 0u, number(shader));
}

// A binary runs the stages of what it was made from: a pipeline, a pipeline's create info, or data this host handed
// out for a binary.
VkShaderStageFlags VulkanBackend::binary_stages(const VkPipelineBinaryCreateInfoKHR &create, uint32_t at) const
{
    AV_SCOPE("VulkanBackend::binary_stages");
    const VkPipelineBinaryKeysAndDataKHR *const given = create.pKeysAndDataInfo;
    if (given != nullptr) {
        if (at >= given->binaryCount) return 0u;
        const VkPipelineBinaryDataKHR &data = given->pPipelineBinaryData[at];
        return static_cast<VkShaderStageFlags>(issued_.mark(IssuedBinaries::Kind::pipeline, data.pData, data.dataSize,
                                                            &given->pPipelineBinaryKeys[at],
                                                            sizeof given->pPipelineBinaryKeys[at]));
    }
    if (create.pPipelineCreateInfo == nullptr) return stages_of(vkproto::HandleKind::pipeline, number(create.pipeline));
    for (auto *link = static_cast<const VkBaseInStructure *>(create.pPipelineCreateInfo->pNext); link != nullptr;
         link = link->pNext) {
        if (link->sType == VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO)
            return graphics_stages(*reinterpret_cast<const VkGraphicsPipelineCreateInfo *>(link));
        if (link->sType == VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO) return VK_SHADER_STAGE_COMPUTE_BIT;
    }
    return 0u;
}

VkResult VulkanBackend::on_vkCreatePipelineBinariesKHR(VkDevice device, const VkPipelineBinaryCreateInfoKHR *pCreateInfo,
                                                       const VkAllocationCallbacks *,
                                                       VkPipelineBinaryHandlesInfoKHR *pBinaries)
{
    AV_SCOPE("VulkanBackend::on_vkCreatePipelineBinariesKHR");
    VkResult verdict = pipeline_verdicts(device, pCreateInfo->pPipelineCreateInfo);
    const VkPipelineBinaryKeysAndDataKHR *const given = pCreateInfo->pKeysAndDataInfo;
    for (uint32_t at = 0u; given != nullptr && at < given->binaryCount && verdict == VK_SUCCESS; at++) {
        const VkPipelineBinaryDataKHR &data = given->pPipelineBinaryData[at];
        if (!issued_.issued(IssuedBinaries::Kind::pipeline, data.pData, data.dataSize, &given->pPipelineBinaryKeys[at],
                            sizeof given->pPipelineBinaryKeys[at])) {
            lines_.write("a pipeline binary this host did not hand out was offered; refused");
            verdict = VK_ERROR_INITIALIZATION_FAILED;
        }
    }
    if (verdict == VK_SUCCESS) {
        const VkResult made = RealVulkanDispatch::on_vkCreatePipelineBinariesKHR(device, pCreateInfo, nullptr, pBinaries);
        if (made < 0 || pBinaries->pPipelineBinaries == nullptr) return made;
        made_through(number(device));
        for (uint32_t at = 0u; at < pBinaries->pipelineBinaryCount; at++)
            keep_with(vkproto::HandleKind::pipeline_binary_khr, number(pBinaries->pPipelineBinaries[at]),
                      uint64_t{binary_stages(*pCreateInfo, at)} << pipeline_stages_shift);
        return made;
    }
    for (uint32_t clear = 0u; pBinaries->pPipelineBinaries != nullptr && clear < pBinaries->pipelineBinaryCount; clear++)
        pBinaries->pPipelineBinaries[clear] = VK_NULL_HANDLE;
    return verdict;
}

VkResult VulkanBackend::on_vkGetPipelineBinaryDataKHR(VkDevice device, const VkPipelineBinaryDataInfoKHR *pInfo,
                                                      VkPipelineBinaryKeyKHR *pPipelineBinaryKey,
                                                      size_t *pPipelineBinaryDataSize, void *pPipelineBinaryData)
{
    AV_SCOPE("VulkanBackend::on_vkGetPipelineBinaryDataKHR");
    const VkResult result = RealVulkanDispatch::on_vkGetPipelineBinaryDataKHR(device, pInfo, pPipelineBinaryKey,
                                                                              pPipelineBinaryDataSize, pPipelineBinaryData);
    if (result == VK_SUCCESS && pPipelineBinaryData != nullptr)
        issued_.issue(IssuedBinaries::Kind::pipeline, pPipelineBinaryData, *pPipelineBinaryDataSize, pPipelineBinaryKey,
                      sizeof *pPipelineBinaryKey,
                      stages_of(vkproto::HandleKind::pipeline_binary_khr, number(pInfo->pipelineBinary)));
    return result;
}

VkResult VulkanBackend::on_vkGetPipelineKeyKHR(VkDevice device, const VkPipelineCreateInfoKHR *pPipelineCreateInfo,
                                               VkPipelineBinaryKeyKHR *pPipelineKey)
{
    AV_SCOPE("VulkanBackend::on_vkGetPipelineKeyKHR");
    const VkResult verdict = pipeline_verdicts(device, pPipelineCreateInfo);
    if (verdict != VK_SUCCESS) return verdict;
    return RealVulkanDispatch::on_vkGetPipelineKeyKHR(device, pPipelineCreateInfo, pPipelineKey);
}


VkResult VulkanBackend::on_vkCreatePipelineCache(VkDevice device, const VkPipelineCacheCreateInfo *pCreateInfo,
                                                 const VkAllocationCallbacks *, VkPipelineCache *pPipelineCache)
{
    AV_SCOPE("VulkanBackend::on_vkCreatePipelineCache");
    VkPipelineCacheCreateInfo asked = *pCreateInfo;
    if (asked.initialDataSize != 0u &&
        !issued_.issued(IssuedBinaries::Kind::pipeline_cache, asked.pInitialData, asked.initialDataSize)) {
        // A cache blob holds driver binaries the driver trusts; one this host did not hand out starts the cache
        // empty, as a driver does with data it cannot use.
        lines_.write("a pipeline cache's initial data was not handed out by this host; the cache starts empty");
        asked.initialDataSize = 0u;
        asked.pInitialData = nullptr;
    }
    return RealVulkanDispatch::on_vkCreatePipelineCache(device, &asked, nullptr, pPipelineCache);
}

VkResult VulkanBackend::on_vkGetPipelineCacheData(VkDevice device, VkPipelineCache pipelineCache, size_t *pDataSize,
                                                  void *pData)
{
    AV_SCOPE("VulkanBackend::on_vkGetPipelineCacheData");
    const VkResult result = RealVulkanDispatch::on_vkGetPipelineCacheData(device, pipelineCache, pDataSize, pData);
    if (result == VK_SUCCESS && pData != nullptr)
        issued_.issue(IssuedBinaries::Kind::pipeline_cache, pData, *pDataSize);
    return result;
}

}
