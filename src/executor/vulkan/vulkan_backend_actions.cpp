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

bool VulkanBackend::bound_for(VkCommandBuffer commandBuffer, BoundPipelines::Action action)
{
    AV_SCOPE("VulkanBackend::bound_for");
    if (bound_.admits(number(commandBuffer), action)) return true;
    return refuse_addresses("an action was recorded with no pipeline or shaders bound of the kind it runs; refused and "
                            "the device is lost");
}

bool VulkanBackend::generated_bound(VkCommandBuffer commandBuffer, const VkGeneratedCommandsInfoEXT &info)
{
    AV_SCOPE("VulkanBackend::generated_bound");
    if (bound_.runs(number(commandBuffer), info.shaderStages)) return true;
    return refuse_addresses("generated commands were recorded with no pipeline or shaders bound for the stages they run; "
                            "refused and the device is lost");
}

void VulkanBackend::on_vkCmdDraw(VkCommandBuffer commandBuffer, uint32_t vertexCount, uint32_t instanceCount,
                                 uint32_t firstVertex, uint32_t firstInstance)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDraw");
    if (!bound_for(commandBuffer, BoundPipelines::Action::draw)) return;
    RealVulkanDispatch::on_vkCmdDraw(commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
}

void VulkanBackend::on_vkCmdDrawIndexed(VkCommandBuffer commandBuffer, uint32_t indexCount, uint32_t instanceCount,
                                        uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawIndexed");
    if (!bound_for(commandBuffer, BoundPipelines::Action::draw)) return;
    RealVulkanDispatch::on_vkCmdDrawIndexed(commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset,
                                            firstInstance);
}

void VulkanBackend::on_vkCmdDrawMultiEXT(VkCommandBuffer commandBuffer, uint32_t drawCount,
                                         const VkMultiDrawInfoEXT *pVertexInfo, uint32_t instanceCount,
                                         uint32_t firstInstance, uint32_t stride)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawMultiEXT");
    if (!bound_for(commandBuffer, BoundPipelines::Action::draw)) return;
    RealVulkanDispatch::on_vkCmdDrawMultiEXT(commandBuffer, drawCount, pVertexInfo, instanceCount, firstInstance, stride);
}

void VulkanBackend::on_vkCmdDrawMultiIndexedEXT(VkCommandBuffer commandBuffer, uint32_t drawCount,
                                                const VkMultiDrawIndexedInfoEXT *pIndexInfo, uint32_t instanceCount,
                                                uint32_t firstInstance, uint32_t stride, const int32_t *pVertexOffset)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawMultiIndexedEXT");
    if (!bound_for(commandBuffer, BoundPipelines::Action::draw)) return;
    RealVulkanDispatch::on_vkCmdDrawMultiIndexedEXT(commandBuffer, drawCount, pIndexInfo, instanceCount, firstInstance,
                                                    stride, pVertexOffset);
}

void VulkanBackend::on_vkCmdDrawMeshTasksEXT(VkCommandBuffer commandBuffer, uint32_t groupCountX, uint32_t groupCountY,
                                             uint32_t groupCountZ)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDrawMeshTasksEXT");
    if (!bound_for(commandBuffer, BoundPipelines::Action::mesh_draw)) return;
    RealVulkanDispatch::on_vkCmdDrawMeshTasksEXT(commandBuffer, groupCountX, groupCountY, groupCountZ);
}

void VulkanBackend::on_vkCmdDispatch(VkCommandBuffer commandBuffer, uint32_t groupCountX, uint32_t groupCountY,
                                     uint32_t groupCountZ)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDispatch");
    if (!bound_for(commandBuffer, BoundPipelines::Action::dispatch)) return;
    RealVulkanDispatch::on_vkCmdDispatch(commandBuffer, groupCountX, groupCountY, groupCountZ);
}

void VulkanBackend::on_vkCmdDispatchBase(VkCommandBuffer commandBuffer, uint32_t baseGroupX, uint32_t baseGroupY,
                                         uint32_t baseGroupZ, uint32_t groupCountX, uint32_t groupCountY,
                                         uint32_t groupCountZ)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDispatchBase");
    if (!bound_for(commandBuffer, BoundPipelines::Action::dispatch)) return;
    RealVulkanDispatch::on_vkCmdDispatchBase(commandBuffer, baseGroupX, baseGroupY, baseGroupZ, groupCountX, groupCountY,
                                             groupCountZ);
}

void VulkanBackend::on_vkCmdDispatchBaseKHR(VkCommandBuffer commandBuffer, uint32_t baseGroupX, uint32_t baseGroupY,
                                            uint32_t baseGroupZ, uint32_t groupCountX, uint32_t groupCountY,
                                            uint32_t groupCountZ)
{
    AV_SCOPE("VulkanBackend::on_vkCmdDispatchBaseKHR");
    on_vkCmdDispatchBase(commandBuffer, baseGroupX, baseGroupY, baseGroupZ, groupCountX, groupCountY, groupCountZ);
}

}
