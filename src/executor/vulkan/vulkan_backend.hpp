#ifndef AV_VULKAN_BACKEND_HPP
#define AV_VULKAN_BACKEND_HPP

#include "core/support/extension_names.hpp"
#include "core/support/object_pool.hpp"
#include "executor/vulkan/bound_pipelines.hpp"
#include "executor/vulkan/guest_device.hpp"
#include "executor/vulkan/vulkan_destroyer.hpp"
#include "executor/monotonic_clock.hpp"
#include "executor/vulkan/issued_binaries.hpp"
#include "executor/vulkan/vulkan_addresses.hpp"
#include "proto/vulkan/host_copy_images.hpp"
#include "executor/vulkan/spirv_validator.hpp"
#include "executor/vulkan/allocation_refusals.hpp"
#include "executor/vulkan/bindable_memory.hpp"
#include "executor/vulkan/bound_descriptor_buffers.hpp"
#include "executor/vulkan/dedicated_imports.hpp"
#include "executor/vulkan/vram_budget.hpp"
#include "executor/vulkan/vulkan_fence_targets.hpp"
#include "executor/vulkan/vulkan_fence_watch.hpp"
#include "executor/vulkan/vulkan_spare_fences.hpp"
#include "executor/gpu_work_window.hpp"
#include "executor/vulkan/vulkan_guard.hpp"
#include "executor/vulkan/vulkan_host_waits.hpp"
#include "executor/vulkan/vulkan_park_host.hpp"
#include "executor/vulkan/vulkan_parked_submits.hpp"
#include "executor/vulkan/vulkan_object_kind.hpp"
#include "executor/vulkan/vulkan_pipeline_kind.hpp"
#include "executor/vulkan/vulkan_queue_families.hpp"
#include "executor/vulkan/vulkan_robust_access.hpp"
#include "executor/vulkan/vulkan_submit_progress.hpp"
#include "executor/vulkan/guest_memory_types.hpp"
#include "executor/host_object_registry.hpp"
#include "executor/session_backend.hpp"
#include "executor/budgeted_heap.hpp"
#include "executor/vulkan/vulkan_submit_timing.hpp"
#include "executor/vulkan/vulkan_set_layouts.hpp"
#include "executor/vulkan/vulkan_sparse_resources.hpp"
#include "executor/vulkan/vulkan_templates.hpp"
#include "executor/vulkan/vulkan_timeline_submit.hpp"
#include "executor/vulkan/push_constant_layouts.hpp"
#include "executor/vulkan/vulkan_query_pools.hpp"
#include "executor/vulkan/shader_group_counts.hpp"
#include "executor/vulkan/specialization_entries.hpp"
#include "executor/vulkan/image_subresources.hpp"
#include "executor/vulkan/command_ranges.hpp"
#include "executor/vulkan/dynamic_buffer_ranges.hpp"
#include "executor/vulkan/pipeline_state_bounds.hpp"
#include "executor/vulkan/recorded_passes.hpp"
#include "executor/vulkan/vulkan_timeline_waits.hpp"
#include "executor/shim/physical_device_list.hpp"
#include "proto/generated/vulkan/vk_real_dispatch.h"
#include "proto/wire/wire_reader.hpp"

#include <stddef.h>
#include <stdint.h>

namespace av {

class SessionLease;

class ByteLedger;

class DriverLog;
class SharedImageShape;
class SharedPayload;

class HostGpu;
class FormatUsages;
class HostMemorySource;
class ImportTable;
class SourceMemory;
class VramLedger;
class HostLifecycleGate;
class VulkanSubmitSet;

class VulkanBackend final : public vkproto::RealVulkanDispatch, public SessionBackend, private VulkanDestroyer, private VulkanParkHost {
public:
    // The stock ICD slices every wait it sends to at most this, so its waits are never cut short.
    static constexpr uint64_t longest_wait_ns = 500000000u;

    explicit VulkanBackend(DriverLog &lines);
    VulkanBackend(BlockSource &blocks, DriverLog &lines);

    void use_vram(ByteLedger *vram, ByteLedger *host);
    void stage_mapped_memory(bool staged);
    void gate_lifecycle(HostLifecycleGate *gate);
    void load_only(PFN_vkGetInstanceProcAddr driver);
    void initialize(const HostGpu &gpu, HostMemorySource *source, ImportTable &imports);

    bool knows(uint32_t command_id) const override;
    [[nodiscard]] bool run(uint32_t command_id, WireReader &payload, WireWriter &reply,
                           WireArena &arena) override;
    bool lost() const override;
    [[nodiscard]] bool lose_device() override;
    void end_batch() override;
    void await_batch() override;
    bool drain(TeardownBudget &budget) override;
    bool poll() override;
    void bind_signal(void (*signal)(void *context), void *context) override;
    void gpu_progress(uint64_t &marked, uint64_t &reached) const override;

    VkResult on_vkCreateInstance(const VkInstanceCreateInfo *pCreateInfo,
                                 const VkAllocationCallbacks *pAllocator,
                                 VkInstance *pInstance) override;
    void     on_vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks *pAllocator) override;

    VkResult on_vkCreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo *pCreateInfo,
                                            const VkAllocationCallbacks *pAllocator,
                                            VkDescriptorSetLayout *pSetLayout) override;
    VkResult on_vkCreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo *pCreateInfo,
                                       const VkAllocationCallbacks *pAllocator,
                                       VkPipelineLayout *pPipelineLayout) override;
    VkResult on_vkCreateDescriptorUpdateTemplate(VkDevice device,
                                                 const VkDescriptorUpdateTemplateCreateInfo *pCreateInfo,
                                                 const VkAllocationCallbacks *pAllocator,
                                                 VkDescriptorUpdateTemplate *pDescriptorUpdateTemplate) override;
    VkResult on_vkCreateDescriptorUpdateTemplateKHR(VkDevice device,
                                                    const VkDescriptorUpdateTemplateCreateInfo *pCreateInfo,
                                                    const VkAllocationCallbacks *pAllocator,
                                                    VkDescriptorUpdateTemplate *pDescriptorUpdateTemplate) override;
    uint64_t template_bytes(VkDescriptorUpdateTemplate made) const override;
    bool     image_copy_bytes(VkImage image, const VkImageSubresourceLayers &layers, VkExtent3D extent,
                              uint32_t row_length, uint32_t image_height, uint64_t &bytes) const override;
    void on_vkUpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet descriptorSet,
                                              VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                              const void *pData) override;
    void on_vkUpdateDescriptorSetWithTemplateKHR(VkDevice device, VkDescriptorSet descriptorSet,
                                                 VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                                 const void *pData) override;
    void on_vkCmdPushDescriptorSetWithTemplateKHR(VkCommandBuffer commandBuffer,
                                                  VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                                  VkPipelineLayout layout, uint32_t set, const void *pData) override;
    void on_vkCmdPushDescriptorSetWithTemplate2KHR(
        VkCommandBuffer commandBuffer, const VkPushDescriptorSetWithTemplateInfo *pPushDescriptorSetWithTemplateInfo) override;
    void on_vkCmdPushDescriptorSetKHR(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint,
                                      VkPipelineLayout layout, uint32_t set, uint32_t descriptorWriteCount,
                                      const VkWriteDescriptorSet *pDescriptorWrites) override;
    void on_vkCmdPushDescriptorSet2KHR(VkCommandBuffer commandBuffer,
                                       const VkPushDescriptorSetInfo *pPushDescriptorSetInfo) override;
    void on_vkGetDescriptorSetLayoutBindingOffsetEXT(VkDevice device, VkDescriptorSetLayout layout, uint32_t binding,
                                                     VkDeviceSize *pOffset) override;

    VkResult on_vkCreateDevice(VkPhysicalDevice physicalDevice,
                               const VkDeviceCreateInfo *pCreateInfo,
                               const VkAllocationCallbacks *pAllocator, VkDevice *pDevice) override;
    void     on_vkDestroyDevice(VkDevice device, const VkAllocationCallbacks *pAllocator) override;
    VkResult on_vkWaitForFences(VkDevice device, uint32_t fenceCount, const VkFence *pFences, VkBool32 waitAll,
                                uint64_t timeout) override;
    VkResult on_vkWaitSemaphores(VkDevice device, const VkSemaphoreWaitInfo *pWaitInfo, uint64_t timeout) override;
    VkResult on_vkWaitSemaphoresKHR(VkDevice device, const VkSemaphoreWaitInfo *pWaitInfo, uint64_t timeout) override;
    VkResult on_vkQueueWaitIdle(VkQueue queue) override;
    VkResult on_vkDeviceWaitIdle(VkDevice device) override;
    VkResult on_vkCreateFence(VkDevice device, const VkFenceCreateInfo *pCreateInfo,
                              const VkAllocationCallbacks *pAllocator, VkFence *pFence) override;
    void     on_vkDestroyFence(VkDevice device, VkFence fence, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroySemaphore(VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks *pAllocator) override;
    VkResult on_vkCreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo *pCreateInfo,
                                  const VkAllocationCallbacks *pAllocator, VkSemaphore *pSemaphore) override;
    VkResult on_vkResetFences(VkDevice device, uint32_t fenceCount, const VkFence *pFences) override;
    void     on_vkGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex,
                                 VkQueue *pQueue) override;
    void     on_vkGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2 *pQueueInfo, VkQueue *pQueue) override;
    VkResult on_vkQueueSubmit(VkQueue queue, uint32_t submitCount, const VkSubmitInfo *pSubmits,
                              VkFence fence) override;
    VkResult on_vkSetEvent(VkDevice device, VkEvent event) override;
    void     on_vkCmdCopyBuffer(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkBuffer dstBuffer,
                                uint32_t regionCount, const VkBufferCopy *pRegions) override;
    void     on_vkCmdFillBuffer(VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset,
                                VkDeviceSize size, uint32_t data) override;
    void     on_vkCmdCopyImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout,
                               VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount,
                               const VkImageCopy *pRegions) override;
    void     on_vkCmdCopyBufferToImage(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkImage dstImage,
                                       VkImageLayout dstImageLayout, uint32_t regionCount,
                                       const VkBufferImageCopy *pRegions) override;
    void     on_vkCmdCopyImageToBuffer(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout,
                                       VkBuffer dstBuffer, uint32_t regionCount,
                                       const VkBufferImageCopy *pRegions) override;
    void on_vkCmdCopyBuffer2(VkCommandBuffer commandBuffer, const VkCopyBufferInfo2 *pCopyBufferInfo) override;
    void on_vkCmdCopyBuffer2KHR(VkCommandBuffer commandBuffer, const VkCopyBufferInfo2 *pCopyBufferInfo) override;
    void on_vkCmdUpdateBuffer(VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset,
                              VkDeviceSize dataSize, const void *pData) override;
    void on_vkCmdBindIndexBuffer(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                 VkIndexType indexType) override;
    void on_vkCmdBindIndexBuffer2KHR(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                     VkDeviceSize size, VkIndexType indexType) override;
    void on_vkCmdDrawIndirect(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, uint32_t drawCount,
                              uint32_t stride) override;
    void on_vkCmdDrawIndexedIndirect(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                     uint32_t drawCount, uint32_t stride) override;
    void on_vkCmdDrawIndirectCount(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                   VkBuffer countBuffer, VkDeviceSize countBufferOffset, uint32_t maxDrawCount,
                                   uint32_t stride) override;
    void on_vkCmdDrawIndirectCountKHR(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                      VkBuffer countBuffer, VkDeviceSize countBufferOffset, uint32_t maxDrawCount,
                                      uint32_t stride) override;
    void on_vkCmdDrawIndexedIndirectCount(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                          VkBuffer countBuffer, VkDeviceSize countBufferOffset, uint32_t maxDrawCount,
                                          uint32_t stride) override;
    void on_vkCmdDrawIndexedIndirectCountKHR(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                             VkBuffer countBuffer, VkDeviceSize countBufferOffset,
                                             uint32_t maxDrawCount, uint32_t stride) override;
    void on_vkCmdDispatchIndirect(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset) override;
    void on_vkCmdDraw(VkCommandBuffer commandBuffer, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex,
                      uint32_t firstInstance) override;
    void on_vkCmdDrawIndexed(VkCommandBuffer commandBuffer, uint32_t indexCount, uint32_t instanceCount,
                             uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) override;
    void on_vkCmdDrawMultiEXT(VkCommandBuffer commandBuffer, uint32_t drawCount, const VkMultiDrawInfoEXT *pVertexInfo,
                              uint32_t instanceCount, uint32_t firstInstance, uint32_t stride) override;
    void on_vkCmdDrawMultiIndexedEXT(VkCommandBuffer commandBuffer, uint32_t drawCount,
                                     const VkMultiDrawIndexedInfoEXT *pIndexInfo, uint32_t instanceCount,
                                     uint32_t firstInstance, uint32_t stride, const int32_t *pVertexOffset) override;
    void on_vkCmdDrawMeshTasksEXT(VkCommandBuffer commandBuffer, uint32_t groupCountX, uint32_t groupCountY,
                                  uint32_t groupCountZ) override;
    void on_vkCmdDispatch(VkCommandBuffer commandBuffer, uint32_t groupCountX, uint32_t groupCountY,
                          uint32_t groupCountZ) override;
    void on_vkCmdDispatchBase(VkCommandBuffer commandBuffer, uint32_t baseGroupX, uint32_t baseGroupY, uint32_t baseGroupZ,
                              uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override;
    void on_vkCmdDispatchBaseKHR(VkCommandBuffer commandBuffer, uint32_t baseGroupX, uint32_t baseGroupY,
                                 uint32_t baseGroupZ, uint32_t groupCountX, uint32_t groupCountY,
                                 uint32_t groupCountZ) override;
    void on_vkCmdDrawMeshTasksIndirectEXT(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                          uint32_t drawCount, uint32_t stride) override;
    void on_vkCmdDrawMeshTasksIndirectCountEXT(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                               VkBuffer countBuffer, VkDeviceSize countBufferOffset,
                                               uint32_t maxDrawCount, uint32_t stride) override;
    void on_vkCmdDrawIndirectByteCountEXT(VkCommandBuffer commandBuffer, uint32_t instanceCount, uint32_t firstInstance,
                                          VkBuffer counterBuffer, VkDeviceSize counterBufferOffset,
                                          uint32_t counterOffset, uint32_t vertexStride) override;
    void on_vkCmdBeginConditionalRenderingEXT(
        VkCommandBuffer commandBuffer, const VkConditionalRenderingBeginInfoEXT *pConditionalRenderingBegin) override;
    void on_vkCmdWriteBufferMarkerAMD(VkCommandBuffer commandBuffer, VkPipelineStageFlagBits pipelineStage,
                                      VkBuffer dstBuffer, VkDeviceSize dstOffset, uint32_t marker) override;
    void on_vkCmdWriteBufferMarker2AMD(VkCommandBuffer commandBuffer, VkPipelineStageFlags2 stage, VkBuffer dstBuffer,
                                       VkDeviceSize dstOffset, uint32_t marker) override;
    void on_vkCmdCopyQueryPoolResults(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t firstQuery,
                                      uint32_t queryCount, VkBuffer dstBuffer, VkDeviceSize dstOffset,
                                      VkDeviceSize stride, VkQueryResultFlags flags) override;
    void on_vkCmdResetQueryPool(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t firstQuery,
                                uint32_t queryCount) override;
    void on_vkCmdBeginQuery(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query,
                            VkQueryControlFlags flags) override;
    void on_vkCmdEndQuery(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query) override;
    void on_vkCmdBeginQueryIndexedEXT(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query,
                                      VkQueryControlFlags flags, uint32_t index) override;
    void on_vkCmdEndQueryIndexedEXT(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query,
                                    uint32_t index) override;
    void on_vkCmdWriteTimestamp(VkCommandBuffer commandBuffer, VkPipelineStageFlagBits pipelineStage,
                                VkQueryPool queryPool, uint32_t query) override;
    void on_vkCmdWriteTimestamp2(VkCommandBuffer commandBuffer, VkPipelineStageFlags2 stage, VkQueryPool queryPool,
                                 uint32_t query) override;
    void on_vkCmdWriteTimestamp2KHR(VkCommandBuffer commandBuffer, VkPipelineStageFlags2 stage, VkQueryPool queryPool,
                                    uint32_t query) override;
    void on_vkCmdWriteAccelerationStructuresPropertiesKHR(VkCommandBuffer commandBuffer,
                                                          uint32_t accelerationStructureCount,
                                                          const VkAccelerationStructureKHR *pAccelerationStructures,
                                                          VkQueryType queryType, VkQueryPool queryPool,
                                                          uint32_t firstQuery) override;
    void on_vkCmdCopyImage2(VkCommandBuffer commandBuffer, const VkCopyImageInfo2 *pCopyImageInfo) override;
    void on_vkCmdCopyImage2KHR(VkCommandBuffer commandBuffer, const VkCopyImageInfo2 *pCopyImageInfo) override;
    void on_vkCmdCopyBufferToImage2(VkCommandBuffer commandBuffer,
                                    const VkCopyBufferToImageInfo2 *pCopyBufferToImageInfo) override;
    void on_vkCmdCopyBufferToImage2KHR(VkCommandBuffer commandBuffer,
                                       const VkCopyBufferToImageInfo2 *pCopyBufferToImageInfo) override;
    void on_vkCmdCopyImageToBuffer2(VkCommandBuffer commandBuffer,
                                    const VkCopyImageToBufferInfo2 *pCopyImageToBufferInfo) override;
    void on_vkCmdCopyImageToBuffer2KHR(VkCommandBuffer commandBuffer,
                                       const VkCopyImageToBufferInfo2 *pCopyImageToBufferInfo) override;
    void on_vkCmdBlitImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout,
                           VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount,
                           const VkImageBlit *pRegions, VkFilter filter) override;
    void on_vkCmdBlitImage2(VkCommandBuffer commandBuffer, const VkBlitImageInfo2 *pBlitImageInfo) override;
    void on_vkCmdBlitImage2KHR(VkCommandBuffer commandBuffer, const VkBlitImageInfo2 *pBlitImageInfo) override;
    void on_vkCmdResolveImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout,
                              VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount,
                              const VkImageResolve *pRegions) override;
    void on_vkCmdResolveImage2(VkCommandBuffer commandBuffer, const VkResolveImageInfo2 *pResolveImageInfo) override;
    void on_vkCmdResolveImage2KHR(VkCommandBuffer commandBuffer, const VkResolveImageInfo2 *pResolveImageInfo) override;
    void on_vkCmdClearColorImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout imageLayout,
                                 const VkClearColorValue *pColor, uint32_t rangeCount,
                                 const VkImageSubresourceRange *pRanges) override;
    void on_vkCmdClearDepthStencilImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout imageLayout,
                                        const VkClearDepthStencilValue *pDepthStencil, uint32_t rangeCount,
                                        const VkImageSubresourceRange *pRanges) override;
    void on_vkCmdBeginRenderPass(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo *pRenderPassBegin,
                                 VkSubpassContents contents) override;
    void on_vkCmdBeginRenderPass2(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo *pRenderPassBegin,
                                  const VkSubpassBeginInfo *pSubpassBeginInfo) override;
    void on_vkCmdBeginRenderPass2KHR(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo *pRenderPassBegin,
                                     const VkSubpassBeginInfo *pSubpassBeginInfo) override;
    void on_vkCmdNextSubpass(VkCommandBuffer commandBuffer, VkSubpassContents contents) override;
    void on_vkCmdNextSubpass2(VkCommandBuffer commandBuffer, const VkSubpassBeginInfo *pSubpassBeginInfo,
                              const VkSubpassEndInfo *pSubpassEndInfo) override;
    void on_vkCmdNextSubpass2KHR(VkCommandBuffer commandBuffer, const VkSubpassBeginInfo *pSubpassBeginInfo,
                                 const VkSubpassEndInfo *pSubpassEndInfo) override;
    void on_vkCmdEndRenderPass(VkCommandBuffer commandBuffer) override;
    void on_vkCmdEndRenderPass2(VkCommandBuffer commandBuffer, const VkSubpassEndInfo *pSubpassEndInfo) override;
    void on_vkCmdEndRenderPass2KHR(VkCommandBuffer commandBuffer, const VkSubpassEndInfo *pSubpassEndInfo) override;
    void on_vkCmdEndRendering(VkCommandBuffer commandBuffer) override;
    void on_vkCmdEndRenderingKHR(VkCommandBuffer commandBuffer) override;
    VkResult on_vkTransitionImageLayoutEXT(VkDevice device, uint32_t transitionCount,
                                           const VkHostImageLayoutTransitionInfo *pTransitions) override;
    void     on_vkCmdWaitEvents(VkCommandBuffer commandBuffer, uint32_t eventCount, const VkEvent *pEvents,
                                VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask,
                                uint32_t memoryBarrierCount, const VkMemoryBarrier *pMemoryBarriers,
                                uint32_t bufferMemoryBarrierCount, const VkBufferMemoryBarrier *pBufferMemoryBarriers,
                                uint32_t imageMemoryBarrierCount, const VkImageMemoryBarrier *pImageMemoryBarriers) override;
    void     on_vkCmdWaitEvents2(VkCommandBuffer commandBuffer, uint32_t eventCount, const VkEvent *pEvents,
                                 const VkDependencyInfo *pDependencyInfos) override;
    void     on_vkCmdWaitEvents2KHR(VkCommandBuffer commandBuffer, uint32_t eventCount, const VkEvent *pEvents,
                                    const VkDependencyInfo *pDependencyInfos) override;
    void     on_vkCmdPipelineBarrier(VkCommandBuffer commandBuffer, VkPipelineStageFlags srcStageMask,
                                     VkPipelineStageFlags dstStageMask, VkDependencyFlags dependencyFlags,
                                     uint32_t memoryBarrierCount, const VkMemoryBarrier *pMemoryBarriers,
                                     uint32_t bufferMemoryBarrierCount, const VkBufferMemoryBarrier *pBufferMemoryBarriers,
                                     uint32_t imageMemoryBarrierCount,
                                     const VkImageMemoryBarrier *pImageMemoryBarriers) override;
    void     on_vkCmdPipelineBarrier2(VkCommandBuffer commandBuffer, const VkDependencyInfo *pDependencyInfo) override;
    void     on_vkCmdPipelineBarrier2KHR(VkCommandBuffer commandBuffer, const VkDependencyInfo *pDependencyInfo) override;
    void     on_vkCmdSetEvent2(VkCommandBuffer commandBuffer, VkEvent event,
                               const VkDependencyInfo *pDependencyInfo) override;
    void     on_vkCmdSetEvent2KHR(VkCommandBuffer commandBuffer, VkEvent event,
                                  const VkDependencyInfo *pDependencyInfo) override;
    void     on_vkCmdExecuteCommands(VkCommandBuffer commandBuffer, uint32_t commandBufferCount,
                                     const VkCommandBuffer *pCommandBuffers) override;
    VkResult on_vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo *pCreateInfo,
                                     const VkAllocationCallbacks *pAllocator, VkShaderModule *pShaderModule) override;
    VkResult on_vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache pipelineCache, uint32_t createInfoCount,
                                          const VkGraphicsPipelineCreateInfo *pCreateInfos,
                                          const VkAllocationCallbacks *pAllocator, VkPipeline *pPipelines) override;
    VkResult on_vkCreateComputePipelines(VkDevice device, VkPipelineCache pipelineCache, uint32_t createInfoCount,
                                         const VkComputePipelineCreateInfo *pCreateInfos,
                                         const VkAllocationCallbacks *pAllocator, VkPipeline *pPipelines) override;
    VkResult on_vkCreateRayTracingPipelinesKHR(VkDevice device, VkDeferredOperationKHR deferredOperation,
                                               VkPipelineCache pipelineCache, uint32_t createInfoCount,
                                               const VkRayTracingPipelineCreateInfoKHR *pCreateInfos,
                                               const VkAllocationCallbacks *pAllocator, VkPipeline *pPipelines) override;
    VkResult on_vkDeferredOperationJoinKHR(VkDevice device, VkDeferredOperationKHR operation) override;
    VkResult on_vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo *pCreateInfo,
                                    const VkAllocationCallbacks *pAllocator, VkCommandPool *pCommandPool) override;

    void on_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physicalDevice,
                                                VkPhysicalDeviceMemoryProperties *pMemoryProperties) override;
    void on_vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physicalDevice,
                                                 VkPhysicalDeviceMemoryProperties2 *pMemoryProperties) override;
    void on_vkGetPhysicalDeviceProperties2(VkPhysicalDevice physicalDevice,
                                           VkPhysicalDeviceProperties2 *pProperties) override;
    void on_vkGetPhysicalDeviceProperties2KHR(VkPhysicalDevice physicalDevice,
                                              VkPhysicalDeviceProperties2 *pProperties) override;
    void on_vkGetPhysicalDeviceMemoryProperties2KHR(VkPhysicalDevice physicalDevice,
                                                    VkPhysicalDeviceMemoryProperties2 *pMemoryProperties) override;

    void on_vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physicalDevice, uint32_t *pQueueFamilyPropertyCount,
                                                     VkQueueFamilyProperties *pQueueFamilyProperties) override;
    void on_vkGetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice physicalDevice, uint32_t *pQueueFamilyPropertyCount,
                                                      VkQueueFamilyProperties2 *pQueueFamilyProperties) override;
    void on_vkGetPhysicalDeviceQueueFamilyProperties2KHR(VkPhysicalDevice physicalDevice, uint32_t *pQueueFamilyPropertyCount,
                                                         VkQueueFamilyProperties2 *pQueueFamilyProperties) override;

    VkResult on_vkCreateBuffer(VkDevice device, const VkBufferCreateInfo *pCreateInfo,
                               const VkAllocationCallbacks *pAllocator, VkBuffer *pBuffer) override;
    VkResult on_vkCreateImage(VkDevice device, const VkImageCreateInfo *pCreateInfo,
                              const VkAllocationCallbacks *pAllocator, VkImage *pImage) override;

    void on_vkGetBufferMemoryRequirements(VkDevice device, VkBuffer buffer,
                                          VkMemoryRequirements *pMemoryRequirements) override;
    void on_vkGetBufferMemoryRequirements2(VkDevice device, const VkBufferMemoryRequirementsInfo2 *pInfo,
                                           VkMemoryRequirements2 *pMemoryRequirements) override;
    void on_vkGetBufferMemoryRequirements2KHR(VkDevice device, const VkBufferMemoryRequirementsInfo2 *pInfo,
                                              VkMemoryRequirements2 *pMemoryRequirements) override;
    void on_vkGetImageMemoryRequirements(VkDevice device, VkImage image,
                                         VkMemoryRequirements *pMemoryRequirements) override;
    void on_vkGetImageMemoryRequirements2(VkDevice device, const VkImageMemoryRequirementsInfo2 *pInfo,
                                          VkMemoryRequirements2 *pMemoryRequirements) override;
    void on_vkGetImageMemoryRequirements2KHR(VkDevice device, const VkImageMemoryRequirementsInfo2 *pInfo,
                                             VkMemoryRequirements2 *pMemoryRequirements) override;
    void on_vkGetDeviceBufferMemoryRequirements(VkDevice device, const VkDeviceBufferMemoryRequirements *pInfo,
                                                VkMemoryRequirements2 *pMemoryRequirements) override;
    void on_vkGetDeviceBufferMemoryRequirementsKHR(VkDevice device, const VkDeviceBufferMemoryRequirements *pInfo,
                                                   VkMemoryRequirements2 *pMemoryRequirements) override;
    void on_vkGetDeviceImageMemoryRequirements(VkDevice device, const VkDeviceImageMemoryRequirements *pInfo,
                                               VkMemoryRequirements2 *pMemoryRequirements) override;
    void on_vkGetDeviceImageMemoryRequirementsKHR(VkDevice device, const VkDeviceImageMemoryRequirements *pInfo,
                                                  VkMemoryRequirements2 *pMemoryRequirements) override;
    void on_vkGetDeviceImageSparseMemoryRequirements(VkDevice device, const VkDeviceImageMemoryRequirements *pInfo,
                                                     uint32_t *pSparseMemoryRequirementCount,
                                                     VkSparseImageMemoryRequirements2 *pSparseMemoryRequirements) override;
    void on_vkGetDeviceImageSparseMemoryRequirementsKHR(
        VkDevice device, const VkDeviceImageMemoryRequirements *pInfo, uint32_t *pSparseMemoryRequirementCount,
        VkSparseImageMemoryRequirements2 *pSparseMemoryRequirements) override;
    void on_vkGetDeviceImageSubresourceLayoutKHR(VkDevice device, const VkDeviceImageSubresourceInfo *pInfo,
                                                 VkSubresourceLayout2 *pLayout) override;

    void on_vkFreeMemory(VkDevice device, VkDeviceMemory memory,
                         const VkAllocationCallbacks *pAllocator) override;

    void destroy(VulkanDestroyKind kind, uint64_t device, uint64_t parent, uint64_t handle) override;

    void     on_vkDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyImageView(VkDevice device, VkImageView imageView, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyBufferView(VkDevice device, VkBufferView bufferView, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroySampler(VkDevice device, VkSampler sampler, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyPipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyPipelineLayout(VkDevice device, VkPipelineLayout pipelineLayout, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyRenderPass(VkDevice device, VkRenderPass renderPass, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyQueryPool(VkDevice device, VkQueryPool queryPool, const VkAllocationCallbacks *pAllocator) override;
    VkResult on_vkCreateAccelerationStructureKHR(VkDevice device, const VkAccelerationStructureCreateInfoKHR *pCreateInfo,
                                                 const VkAllocationCallbacks *pAllocator,
                                                 VkAccelerationStructureKHR *pAccelerationStructure) override;
    void     on_vkDestroyAccelerationStructureKHR(VkDevice device, VkAccelerationStructureKHR accelerationStructure,
                                                  const VkAllocationCallbacks *pAllocator) override;
    VkDeviceAddress on_vkGetBufferDeviceAddress(VkDevice device, const VkBufferDeviceAddressInfo *pInfo) override;
    VkDeviceAddress on_vkGetBufferDeviceAddressKHR(VkDevice device, const VkBufferDeviceAddressInfo *pInfo) override;
    void on_vkCmdBuildAccelerationStructuresKHR(VkCommandBuffer commandBuffer, uint32_t infoCount,
                                                const VkAccelerationStructureBuildGeometryInfoKHR *pInfos,
                                                const VkAccelerationStructureBuildRangeInfoKHR **ppBuildRangeInfos) override;
    void on_vkCmdBuildAccelerationStructuresIndirectKHR(VkCommandBuffer commandBuffer, uint32_t infoCount,
                                                        const VkAccelerationStructureBuildGeometryInfoKHR *pInfos,
                                                        const VkDeviceAddress *pIndirectDeviceAddresses,
                                                        const uint32_t *pIndirectStrides,
                                                        const uint32_t **ppMaxPrimitiveCounts) override;
    void on_vkCmdTraceRaysKHR(VkCommandBuffer commandBuffer, const VkStridedDeviceAddressRegionKHR *pRaygenShaderBindingTable,
                              const VkStridedDeviceAddressRegionKHR *pMissShaderBindingTable,
                              const VkStridedDeviceAddressRegionKHR *pHitShaderBindingTable,
                              const VkStridedDeviceAddressRegionKHR *pCallableShaderBindingTable, uint32_t width,
                              uint32_t height, uint32_t depth) override;
    void on_vkCmdTraceRaysIndirectKHR(VkCommandBuffer commandBuffer,
                                      const VkStridedDeviceAddressRegionKHR *pRaygenShaderBindingTable,
                                      const VkStridedDeviceAddressRegionKHR *pMissShaderBindingTable,
                                      const VkStridedDeviceAddressRegionKHR *pHitShaderBindingTable,
                                      const VkStridedDeviceAddressRegionKHR *pCallableShaderBindingTable,
                                      VkDeviceAddress indirectDeviceAddress) override;
    void on_vkCmdTraceRaysIndirect2KHR(VkCommandBuffer commandBuffer, VkDeviceAddress indirectDeviceAddress) override;
    void on_vkCmdBindDescriptorBuffersEXT(VkCommandBuffer commandBuffer, uint32_t bufferCount,
                                          const VkDescriptorBufferBindingInfoEXT *pBindingInfos) override;
    VkResult on_vkCreateIndirectCommandsLayoutEXT(VkDevice device, const VkIndirectCommandsLayoutCreateInfoEXT *pCreateInfo,
                                                  const VkAllocationCallbacks *pAllocator,
                                                  VkIndirectCommandsLayoutEXT *pIndirectCommandsLayout) override;
    void     on_vkDestroyIndirectCommandsLayoutEXT(VkDevice device, VkIndirectCommandsLayoutEXT indirectCommandsLayout,
                                                   const VkAllocationCallbacks *pAllocator) override;
    VkResult on_vkCreateIndirectExecutionSetEXT(VkDevice device, const VkIndirectExecutionSetCreateInfoEXT *pCreateInfo,
                                                const VkAllocationCallbacks *pAllocator,
                                                VkIndirectExecutionSetEXT *pIndirectExecutionSet) override;
    void     on_vkDestroyIndirectExecutionSetEXT(VkDevice device, VkIndirectExecutionSetEXT indirectExecutionSet,
                                                 const VkAllocationCallbacks *pAllocator) override;
    void     on_vkUpdateIndirectExecutionSetPipelineEXT(VkDevice device, VkIndirectExecutionSetEXT indirectExecutionSet,
                                                        uint32_t executionSetWriteCount,
                                                        const VkWriteIndirectExecutionSetPipelineEXT *pExecutionSetWrites) override;
    void     on_vkUpdateIndirectExecutionSetShaderEXT(VkDevice device, VkIndirectExecutionSetEXT indirectExecutionSet,
                                                      uint32_t executionSetWriteCount,
                                                      const VkWriteIndirectExecutionSetShaderEXT *pExecutionSetWrites) override;
    void     on_vkCmdPreprocessGeneratedCommandsEXT(VkCommandBuffer commandBuffer,
                                                    const VkGeneratedCommandsInfoEXT *pGeneratedCommandsInfo,
                                                    VkCommandBuffer stateCommandBuffer) override;
    void     on_vkCmdExecuteGeneratedCommandsEXT(VkCommandBuffer commandBuffer, VkBool32 isPreprocessed,
                                                 const VkGeneratedCommandsInfoEXT *pGeneratedCommandsInfo) override;
    void on_vkGetDescriptorEXT(VkDevice device, const VkDescriptorGetInfoEXT *pDescriptorInfo, size_t dataSize,
                               void *pDescriptor) override;
    void on_vkCmdPushConstants(VkCommandBuffer commandBuffer, VkPipelineLayout layout, VkShaderStageFlags stageFlags,
                               uint32_t offset, uint32_t size, const void *pValues) override;
    void on_vkCmdPushConstants2KHR(VkCommandBuffer commandBuffer, const VkPushConstantsInfo *pPushConstantsInfo) override;
    void on_vkCmdSetViewport(VkCommandBuffer commandBuffer, uint32_t firstViewport, uint32_t viewportCount,
                             const VkViewport *pViewports) override;
    void on_vkCmdSetScissor(VkCommandBuffer commandBuffer, uint32_t firstScissor, uint32_t scissorCount,
                            const VkRect2D *pScissors) override;
    void on_vkCmdSetViewportWithCount(VkCommandBuffer commandBuffer, uint32_t viewportCount,
                                      const VkViewport *pViewports) override;
    void on_vkCmdSetViewportWithCountEXT(VkCommandBuffer commandBuffer, uint32_t viewportCount,
                                         const VkViewport *pViewports) override;
    void on_vkCmdSetScissorWithCount(VkCommandBuffer commandBuffer, uint32_t scissorCount,
                                     const VkRect2D *pScissors) override;
    void on_vkCmdSetScissorWithCountEXT(VkCommandBuffer commandBuffer, uint32_t scissorCount,
                                        const VkRect2D *pScissors) override;
    void on_vkCmdSetVertexInputEXT(VkCommandBuffer commandBuffer, uint32_t vertexBindingDescriptionCount,
                                   const VkVertexInputBindingDescription2EXT *pVertexBindingDescriptions,
                                   uint32_t vertexAttributeDescriptionCount,
                                   const VkVertexInputAttributeDescription2EXT *pVertexAttributeDescriptions) override;
    void on_vkCmdSetSampleLocationsEXT(VkCommandBuffer commandBuffer,
                                       const VkSampleLocationsInfoEXT *pSampleLocationsInfo) override;
    void on_vkCmdSetColorBlendEnableEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment, uint32_t attachmentCount,
                                        const VkBool32 *pColorBlendEnables) override;
    void on_vkCmdSetColorBlendEquationEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment,
                                          uint32_t attachmentCount,
                                          const VkColorBlendEquationEXT *pColorBlendEquations) override;
    void on_vkCmdSetColorWriteMaskEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment, uint32_t attachmentCount,
                                      const VkColorComponentFlags *pColorWriteMasks) override;
    void on_vkCmdSetColorBlendAdvancedEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment,
                                          uint32_t attachmentCount,
                                          const VkColorBlendAdvancedEXT *pColorBlendAdvanced) override;
    void on_vkCmdSetColorWriteEnableEXT(VkCommandBuffer commandBuffer, uint32_t attachmentCount,
                                        const VkBool32 *pColorWriteEnables) override;
    void on_vkCmdSetRenderingAttachmentLocationsKHR(VkCommandBuffer commandBuffer,
                                                    const VkRenderingAttachmentLocationInfo *pLocationInfo) override;
    void on_vkCmdSetRenderingInputAttachmentIndicesKHR(
        VkCommandBuffer commandBuffer, const VkRenderingInputAttachmentIndexInfo *pInputAttachmentIndexInfo) override;
    VkResult on_vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo *pCreateInfo,
                                   const VkAllocationCallbacks *pAllocator, VkRenderPass *pRenderPass) override;
    VkResult on_vkCreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2 *pCreateInfo,
                                    const VkAllocationCallbacks *pAllocator, VkRenderPass *pRenderPass) override;
    VkResult on_vkCreateRenderPass2KHR(VkDevice device, const VkRenderPassCreateInfo2 *pCreateInfo,
                                       const VkAllocationCallbacks *pAllocator, VkRenderPass *pRenderPass) override;
    void on_vkCmdBeginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo *pRenderingInfo) override;
    void on_vkCmdBeginRenderingKHR(VkCommandBuffer commandBuffer, const VkRenderingInfo *pRenderingInfo) override;
    void on_vkCmdClearAttachments(VkCommandBuffer commandBuffer, uint32_t attachmentCount,
                                  const VkClearAttachment *pAttachments, uint32_t rectCount,
                                  const VkClearRect *pRects) override;
    void on_vkCmdBindPipeline(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint,
                              VkPipeline pipeline) override;
    void on_vkCmdBindDescriptorSets(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint,
                                    VkPipelineLayout layout, uint32_t firstSet, uint32_t descriptorSetCount,
                                    const VkDescriptorSet *pDescriptorSets, uint32_t dynamicOffsetCount,
                                    const uint32_t *pDynamicOffsets) override;
    void on_vkCmdBindDescriptorSets2KHR(VkCommandBuffer commandBuffer,
                                        const VkBindDescriptorSetsInfo *pBindDescriptorSetsInfo) override;
    void on_vkCmdBindVertexBuffers(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount,
                                   const VkBuffer *pBuffers, const VkDeviceSize *pOffsets) override;
    void on_vkCmdBindVertexBuffers2(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount,
                                    const VkBuffer *pBuffers, const VkDeviceSize *pOffsets, const VkDeviceSize *pSizes,
                                    const VkDeviceSize *pStrides) override;
    void on_vkCmdBindVertexBuffers2EXT(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount,
                                       const VkBuffer *pBuffers, const VkDeviceSize *pOffsets,
                                       const VkDeviceSize *pSizes, const VkDeviceSize *pStrides) override;
    void on_vkCmdBindTransformFeedbackBuffersEXT(VkCommandBuffer commandBuffer, uint32_t firstBinding,
                                                 uint32_t bindingCount, const VkBuffer *pBuffers,
                                                 const VkDeviceSize *pOffsets, const VkDeviceSize *pSizes) override;
    void on_vkCmdBeginTransformFeedbackEXT(VkCommandBuffer commandBuffer, uint32_t firstCounterBuffer,
                                           uint32_t counterBufferCount, const VkBuffer *pCounterBuffers,
                                           const VkDeviceSize *pCounterBufferOffsets) override;
    void on_vkCmdEndTransformFeedbackEXT(VkCommandBuffer commandBuffer, uint32_t firstCounterBuffer,
                                         uint32_t counterBufferCount, const VkBuffer *pCounterBuffers,
                                         const VkDeviceSize *pCounterBufferOffsets) override;
    void on_vkCmdSetDescriptorBufferOffsetsEXT(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint,
                                               VkPipelineLayout layout, uint32_t firstSet, uint32_t setCount,
                                               const uint32_t *pBufferIndices, const VkDeviceSize *pOffsets) override;
    void on_vkCmdSetDescriptorBufferOffsets2EXT(
        VkCommandBuffer commandBuffer, const VkSetDescriptorBufferOffsetsInfoEXT *pSetDescriptorBufferOffsetsInfo) override;
    void on_vkCmdBindDescriptorBufferEmbeddedSamplersEXT(VkCommandBuffer commandBuffer,
                                                         VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout,
                                                         uint32_t set) override;
    void on_vkCmdBindDescriptorBufferEmbeddedSamplers2EXT(
        VkCommandBuffer                                    commandBuffer,
        const VkBindDescriptorBufferEmbeddedSamplersInfoEXT *pBindDescriptorBufferEmbeddedSamplersInfo) override;
    VkResult on_vkCreatePipelineCache(VkDevice device, const VkPipelineCacheCreateInfo *pCreateInfo,
                                      const VkAllocationCallbacks *pAllocator, VkPipelineCache *pPipelineCache) override;
    VkResult on_vkGetPipelineCacheData(VkDevice device, VkPipelineCache pipelineCache, size_t *pDataSize,
                                       void *pData) override;
    VkResult on_vkCreateQueryPool(VkDevice device, const VkQueryPoolCreateInfo *pCreateInfo,
                                  const VkAllocationCallbacks *pAllocator, VkQueryPool *pQueryPool) override;
    VkResult on_vkGetQueryPoolResults(VkDevice device, VkQueryPool queryPool, uint32_t firstQuery, uint32_t queryCount,
                                      size_t dataSize, void *pData, VkDeviceSize stride,
                                      VkQueryResultFlags flags) override;
    void     on_vkResetQueryPool(VkDevice device, VkQueryPool queryPool, uint32_t firstQuery,
                                 uint32_t queryCount) override;
    VkResult on_vkGetRayTracingShaderGroupHandlesKHR(VkDevice device, VkPipeline pipeline, uint32_t firstGroup,
                                                     uint32_t groupCount, size_t dataSize, void *pData) override;
    VkDeviceSize on_vkGetRayTracingShaderGroupStackSizeKHR(VkDevice device, VkPipeline pipeline, uint32_t group,
                                                           VkShaderGroupShaderKHR groupShader) override;
    VkResult on_vkCopyMemoryToImageEXT(VkDevice device, const VkCopyMemoryToImageInfo *pCopyMemoryToImageInfo) override;
    VkResult on_vkCopyImageToMemoryEXT(VkDevice device, const VkCopyImageToMemoryInfo *pCopyImageToMemoryInfo) override;
    VkResult on_vkCopyImageToImageEXT(VkDevice device, const VkCopyImageToImageInfo *pCopyImageToImageInfo) override;
    void     on_vkGetImageSubresourceLayout(VkDevice device, VkImage image, const VkImageSubresource *pSubresource,
                                            VkSubresourceLayout *pLayout) override;
    void     on_vkGetImageSubresourceLayout2KHR(VkDevice device, VkImage image, const VkImageSubresource2 *pSubresource,
                                                VkSubresourceLayout2 *pLayout) override;
    void     on_vkGetImageSubresourceLayout2EXT(VkDevice device, VkImage image, const VkImageSubresource2 *pSubresource,
                                                VkSubresourceLayout2 *pLayout) override;
    VkResult on_vkCreateShadersEXT(VkDevice device, uint32_t createInfoCount, const VkShaderCreateInfoEXT *pCreateInfos,
                                   const VkAllocationCallbacks *pAllocator, VkShaderEXT *pShaders) override;
    VkResult on_vkGetShaderBinaryDataEXT(VkDevice device, VkShaderEXT shader, size_t *pDataSize, void *pData) override;
    void     on_vkCmdBindShadersEXT(VkCommandBuffer commandBuffer, uint32_t stageCount, const VkShaderStageFlagBits *pStages,
                                    const VkShaderEXT *pShaders) override;
    void     on_vkDestroyShaderEXT(VkDevice device, VkShaderEXT shader, const VkAllocationCallbacks *pAllocator) override;
    VkResult on_vkCreatePipelineBinariesKHR(VkDevice device, const VkPipelineBinaryCreateInfoKHR *pCreateInfo,
                                            const VkAllocationCallbacks *pAllocator,
                                            VkPipelineBinaryHandlesInfoKHR *pBinaries) override;
    VkResult on_vkGetPipelineBinaryDataKHR(VkDevice device, const VkPipelineBinaryDataInfoKHR *pInfo,
                                           VkPipelineBinaryKeyKHR *pPipelineBinaryKey, size_t *pPipelineBinaryDataSize,
                                           void *pPipelineBinaryData) override;
    VkResult on_vkGetPipelineKeyKHR(VkDevice device, const VkPipelineCreateInfoKHR *pPipelineCreateInfo,
                                    VkPipelineBinaryKeyKHR *pPipelineKey) override;
    void     on_vkDestroyEvent(VkDevice device, VkEvent event, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout descriptorSetLayout, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyDescriptorPool(VkDevice device, VkDescriptorPool descriptorPool, const VkAllocationCallbacks *pAllocator) override;
    void     on_vkDestroyCommandPool(VkDevice device, VkCommandPool commandPool, const VkAllocationCallbacks *pAllocator) override;
    VkResult on_vkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo *pAllocateInfo,
                                         VkCommandBuffer *pCommandBuffers) override;
    void     on_vkFreeCommandBuffers(VkDevice device, VkCommandPool commandPool, uint32_t commandBufferCount, const VkCommandBuffer *pCommandBuffers) override;
    VkResult on_vkFreeDescriptorSets(VkDevice device, VkDescriptorPool descriptorPool, uint32_t descriptorSetCount, const VkDescriptorSet *pDescriptorSets) override;
    VkResult on_vkAllocateDescriptorSets(VkDevice device, const VkDescriptorSetAllocateInfo *pAllocateInfo,
                                         VkDescriptorSet *pDescriptorSets) override;
    VkResult on_vkResetDescriptorPool(VkDevice device, VkDescriptorPool descriptorPool, VkDescriptorPoolResetFlags flags) override;
    VkResult on_vkResetCommandPool(VkDevice device, VkCommandPool commandPool, VkCommandPoolResetFlags flags) override;
    VkResult on_vkBeginCommandBuffer(VkCommandBuffer commandBuffer, const VkCommandBufferBeginInfo *pBeginInfo) override;
    VkResult on_vkResetCommandBuffer(VkCommandBuffer commandBuffer, VkCommandBufferResetFlags flags) override;
    VkResult on_vkBindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize memoryOffset) override;
    VkResult on_vkBindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize memoryOffset) override;
    VkResult on_vkBindBufferMemory2(VkDevice device, uint32_t bindInfoCount, const VkBindBufferMemoryInfo *pBindInfos) override;
    VkResult on_vkBindBufferMemory2KHR(VkDevice device, uint32_t bindInfoCount, const VkBindBufferMemoryInfo *pBindInfos) override;
    VkResult on_vkBindImageMemory2(VkDevice device, uint32_t bindInfoCount, const VkBindImageMemoryInfo *pBindInfos) override;
    VkResult on_vkBindImageMemory2KHR(VkDevice device, uint32_t bindInfoCount, const VkBindImageMemoryInfo *pBindInfos) override;
    VkResult on_vkCreateImageView(VkDevice device, const VkImageViewCreateInfo *pCreateInfo, const VkAllocationCallbacks *pAllocator, VkImageView *pView) override;
    VkResult on_vkCreateBufferView(VkDevice device, const VkBufferViewCreateInfo *pCreateInfo, const VkAllocationCallbacks *pAllocator, VkBufferView *pView) override;
    VkResult on_vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo *pCreateInfo, const VkAllocationCallbacks *pAllocator, VkFramebuffer *pFramebuffer) override;
    void     on_vkUpdateDescriptorSets(VkDevice device, uint32_t descriptorWriteCount, const VkWriteDescriptorSet *pDescriptorWrites, uint32_t descriptorCopyCount, const VkCopyDescriptorSet *pDescriptorCopies) override;
    VkResult on_vkQueueSubmit2(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2 *pSubmits, VkFence fence) override;
    VkResult on_vkQueueSubmit2KHR(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2 *pSubmits, VkFence fence) override;
    void     on_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2 *pFeatures) override;
    void     on_vkGetPhysicalDeviceFeatures2KHR(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2 *pFeatures) override;
    void     on_vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice physicalDevice, VkFormat format,
                                                    VkFormatProperties *pFormatProperties) override;
    void     on_vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice physicalDevice, VkFormat format,
                                                     VkFormatProperties2 *pFormatProperties) override;
    void     on_vkGetPhysicalDeviceFormatProperties2KHR(VkPhysicalDevice physicalDevice, VkFormat format,
                                                        VkFormatProperties2 *pFormatProperties) override;
    VkResult on_vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice physicalDevice, VkFormat format,
                                                         VkImageType type, VkImageTiling tiling,
                                                         VkImageUsageFlags usage, VkImageCreateFlags flags,
                                                         VkImageFormatProperties *pImageFormatProperties) override;
    VkResult on_vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice                        physicalDevice,
                                                          const VkPhysicalDeviceImageFormatInfo2 *pImageFormatInfo,
                                                          VkImageFormatProperties2 *pImageFormatProperties) override;
    VkResult on_vkGetPhysicalDeviceImageFormatProperties2KHR(VkPhysicalDevice                        physicalDevice,
                                                             const VkPhysicalDeviceImageFormatInfo2 *pImageFormatInfo,
                                                             VkImageFormatProperties2 *pImageFormatProperties) override;
    VkResult on_vkQueueBindSparse(VkQueue queue, uint32_t bindInfoCount, const VkBindSparseInfo *pBindInfo, VkFence fence) override;

    VkResult on_vkGetMemoryFdKHR(VkDevice device, const VkMemoryGetFdInfoKHR *pGetFdInfo,
                                 int *pFd) override;
    VkResult on_vkGetSemaphoreFdKHR(VkDevice device, const VkSemaphoreGetFdInfoKHR *pGetFdInfo,
                                    int *pFd) override;
    VkResult on_vkGetFenceFdKHR(VkDevice device, const VkFenceGetFdInfoKHR *pGetFdInfo, int *pFd) override;
    VkResult on_vkGetMemoryFdPropertiesKHR(VkDevice device, VkExternalMemoryHandleTypeFlagBits handleType, int fd,
                                           VkMemoryFdPropertiesKHR *pMemoryFdProperties) override;
    VkResult on_vkImportSemaphoreFdKHR(VkDevice device,
                                       const VkImportSemaphoreFdInfoKHR *pImportSemaphoreFdInfo) override;
    VkResult on_vkImportFenceFdKHR(VkDevice device, const VkImportFenceFdInfoKHR *pImportFenceFdInfo) override;
    VkResult on_vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo *pAllocateInfo,
                                 const VkAllocationCallbacks *pAllocator,
                                 VkDeviceMemory *pMemory) override;

    VkResult on_vkEnumeratePhysicalDevices(VkInstance instance, uint32_t *pPhysicalDeviceCount,
                                           VkPhysicalDevice *pPhysicalDevices) override;
    VkResult on_vkEnumeratePhysicalDeviceGroups(VkInstance instance, uint32_t *pPhysicalDeviceGroupCount,
                                                VkPhysicalDeviceGroupProperties *pPhysicalDeviceGroupProperties) override;
    VkResult on_vkEnumeratePhysicalDeviceGroupsKHR(VkInstance instance, uint32_t *pPhysicalDeviceGroupCount,
                                                   VkPhysicalDeviceGroupProperties *pPhysicalDeviceGroupProperties) override;

    [[nodiscard]] bool adopt(SourceMemory &memory, const BlobRole &role, uint64_t &handle) override;
    void abandon(const SourceMemory &memory, uint64_t handle) override;
    void unbind_arena(const SourceMemory &memory) override;
    void retire_arena(const SourceMemory &memory) override;

    [[nodiscard]] bool export_object(uint32_t kind, uint64_t wire_handle, SharedPayload &payload) override;
    [[nodiscard]] bool import_object(uint32_t kind, const SharedPayload &payload, uint64_t size,
                                     const SharedImageShape &shape, uint64_t into,
                                     uint64_t &wire_handle, uint64_t &detail) override;
    void               release_object(uint32_t kind, uint64_t wire_handle, uint64_t detail) override;

    void use_host_ram(ByteLedger *ledger, uint64_t limit) override;
    void lease_from(SessionLease *lease) override;

    void     shut_down() override;
    void     let_go_of_thread() override;
    void     leave_device() override;

    uint64_t ran() const;
    bool     room_for(uint64_t handles) override;
    void     made(vkproto::HandleKind kind, uint64_t handle) override;
    bool     handle_for(vkproto::HandleKind kind, uint64_t wire, uint64_t &handle) const override;
    void     made_through(uint64_t parent) override;
    void     ended(uint64_t raw) override;
    void     children_ended(uint64_t raw) override;
    bool     knows_handle(uint64_t raw) const;
    bool     knows_handle(uint64_t raw, VulkanObjectKind kind) const;

private:
    friend struct VulkanBackendProbe;

    enum class Hold : uint8_t { proceed, parked, refused };

    // The device a device-level extension command's first handle belongs to, found once as the command is admitted
    // and held only while that command runs.
    struct EntryOwner {
        uint64_t     handle_;
        GuestDevice *device_;
    };

    template <typename Submit>
    struct Stamp {
        const Submit *sent_;
        uint32_t      count_;
        VkSemaphore   semaphore_;
        uint64_t      value_;
    };

    template <typename Submit>
    bool stamp(VkQueue queue, uint64_t device, const Submit *submits, uint32_t count, Stamp<Submit> &out);
    void note_fence(VkFence fence, VkSemaphore semaphore, uint64_t value);
    VkResult create_lowered(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo *base, VkDevice *pDevice,
                            VkDeviceCreateInfo &made_with);
    VkResult serve(VkPhysicalDevice physical, const VkDeviceCreateInfo &guest, const VkDeviceCreateInfo &made_with,
                   VkDevice device, uint32_t slots);
    VkResult make_whole(VkPhysicalDevice physical, const VkDeviceCreateInfo &guest, const VkDeviceCreateInfo &made_with,
                        VkDevice device, uint32_t slots);
    void     abandon(VkDevice device, uint32_t slots);

    bool event_unset(uint64_t device, uint64_t event) override;
    bool replay(uint32_t command, const uint8_t *frame, size_t bytes) override;
    void release_mark(uint64_t mark) override;
    void lose() override;

    [[nodiscard]] Status gather(const VkSubmitInfo *submits, uint32_t count, VulkanSubmitSet &set) const;
    [[nodiscard]] Status gather(const VkSubmitInfo2 *submits, uint32_t count, VulkanSubmitSet &set) const;
    [[nodiscard]] Status gather(const VkBindSparseInfo *binds, uint32_t count, VulkanSubmitSet &set) const;
    template <typename Submit>
    Hold hold_back(VkQueue queue, uint64_t device, uint64_t mark, const Submit *submits, uint32_t count);
    bool events_unset(uint64_t device, const VulkanSubmitSet &set);
    bool host_settable(const VkDependencyInfo &dependency) const;
    void note_waits(VkCommandBuffer commandBuffer, uint32_t count, const VkEvent *events);
    void pace_window(uint64_t mark, uint64_t device);
    void wait_events2(VkCommandBuffer commandBuffer, uint32_t count, const VkEvent *events,
                      const VkDependencyInfo *dependencies);
    void forget_recording(uint64_t buffer);
    void forget_recordings_under(uint64_t pool);
    void forget_recordings_of(uint64_t device);
    uint64_t bounded(uint64_t timeout) const;
    VkResult idle_within(uint64_t device);
    void     unstall(VkDevice device);

    [[nodiscard]] Status enable_identity(VkInstanceCreateInfo &create);
    void adopt_host_version(VkInstanceCreateInfo &create);
    [[nodiscard]] Status enable_memory_import(VkDeviceCreateInfo &create, uint32_t &importing,
                                              const char *priority_extension);
    // made_with is left holding the extension names the device was made with.
    VkResult create_host_device(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo *pCreateInfo,
                                const char *priority_extension, VkDevice *pDevice, VkDeviceCreateInfo &made_with);

    void keep(uint64_t raw, VulkanObjectKind kind, uint64_t bytes);
    static constexpr uint32_t max_child_marks = 128u;

    void     release_children(uint64_t parent, uint64_t device);
    bool     take_pooled(uint64_t pool, uint64_t child);
    bool     children_marks(uint64_t parent, uint64_t device, uint64_t *marks, uint32_t &count);
    uint64_t owning(uint64_t handle, VulkanObjectKind kind) const;
    uint64_t owning_device(uint64_t handle) const;
    PFN_vkVoidFunction device_entry(uint64_t handle, vkproto::DeviceEntry entry) override;
    PFN_vkVoidFunction instance_entry(uint64_t handle, const char *name) override;
    void               unresolved(const char *name) override;
    uint64_t device_of_buffer(uint64_t handle) const;
    bool     reusable(VkCommandBuffer commandBuffer);
    void     refuse_reuse();
    bool     queue_admits(uint32_t command_id, const WireReader &payload) const;
    bool     extension_admits(uint32_t command_id, const WireReader &payload, EntryOwner &found);
    bool     command_refused(uint32_t command_id) const;
    [[nodiscard]] bool learn_families(VkPhysicalDevice physical);
    bool     refuse_families(const char *what);
    void     took_queue(VkDevice device, uint32_t family, VkQueue *pQueue);
    bool     submittable(VkQueue queue, uint64_t buffer);
    bool     executes(VkCommandBuffer commandBuffer, uint32_t count, const VkCommandBuffer *buffers);
    bool     runs_on(VkQueue queue, const VkSubmitInfo *submits, uint32_t count);
    bool     runs_on(VkQueue queue, const VkSubmitInfo2 *submits, uint32_t count);
    bool     barriers_admitted(VkCommandBuffer commandBuffer, uint32_t buffer_count, const VkBufferMemoryBarrier *buffers,
                               uint32_t image_count, const VkImageMemoryBarrier *images);
    bool     barriers_admitted(VkCommandBuffer commandBuffer, const VkDependencyInfo &dependency);
    bool     shared_within(VkDevice device, const VkBufferCreateInfo &create);
    bool     shared_within(VkDevice device, const VkImageCreateInfo &create);
    bool     modifier_shared(VkPhysicalDevice physical, const void *next);
    bool     names(vkproto::HandleKind kind, uint64_t wire) const;
    bool     holds_as(uint64_t wire, vkproto::HandleKind kind) const;
    void     begin_command();
    bool     template_named(VkDescriptorUpdateTemplate made, const void *data, uint64_t set, uint64_t device,
                            const VulkanSetLayout *pushed);
    const VulkanSetLayout *template_target(uint64_t made, uint64_t set, const VulkanSetLayout *pushed,
                                           uint32_t &variable) const;
    const VulkanSetLayout *push_layout(VkPipelineLayout layout, uint32_t set, const void *next) const;
    bool     writes_admitted(const VkWriteDescriptorSet *writes, uint32_t count, const VulkanSetLayout *pushed);
    bool     copies_admitted(const VkCopyDescriptorSet *copies, uint32_t count);
    bool     variable_count(const VkDescriptorSetAllocateInfo &allocate, uint32_t index, uint32_t &variable) const;
    bool     layout_supported(VkDevice device, const VkDescriptorSetLayoutCreateInfo &create);
    void     forget_sets(uint64_t pool);
    bool     resolved(const VulkanTemplates::Reference &reference, uint64_t &handle) const;
    void let_go(uint64_t raw, VulkanObjectKind kind);
    void end_children(uint64_t device);
    void end_fence(VkDevice device, VkFence fence);
    void end_spare_fences(VkDevice device);
    void forget_spare_fences(VkDevice device);
    void end_child(uint64_t device, vkproto::HandleKind kind, uint64_t child);
    void close_books();
    void     end_instance(uint64_t instance);
    void     end_device(uint64_t device);
    uint64_t device_under(uint64_t instance) const;
    [[nodiscard]] bool kept_on(const GuestDevice &device, uint64_t made);
    GuestDevice       *forgot(uint64_t made);
    bool               share_held(uint64_t memory) const;
    GuestDevice       *device_of(uint64_t device);
    GuestDevice       *importer_of(uint64_t device);
    GuestDevice       *owner_of(uint64_t made);
    [[nodiscard]] bool import_memory(GuestDevice &device, int fd, uint64_t size, uint64_t &wire_handle);
    bool               image_fits(VkDevice device, const VkBindImageMemoryInfo &bind);
    bool               buffer_fits(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset);
    bool               bind_fits(const char *what, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize bytes);
    bool               refuse_sparse(const char *what);
    bool               sparse_admitted(VkDevice device, const VkBindSparseInfo *binds, uint32_t count);
    bool               opaque_admitted(const VkSparseMemoryBind *binds, uint32_t count, const VkMemoryRequirements &needs,
                                       bool buffer);
    bool               image_blocks_admitted(VkDevice device, const VkSparseImageMemoryBindInfo &info);
    [[nodiscard]] bool sparse_held(VkDevice device, const VkBindSparseInfo *binds, uint32_t count);
    bool               dedicates(const VkBindImageMemoryInfo &bind) const;
    bool               dedicate_bind(VkDevice device, const VkBindImageMemoryInfo &bind, uint64_t &used);
    [[nodiscard]] bool import_payload(const SharedPayload &payload, uint64_t into, uint64_t &wire_handle,
                                      uint64_t &detail);
    bool               imports_nothing(const void *next) const;
    bool               exports_memory(const void *next) const;
    bool               replays_capture(const void *next) const;
    VkResult           keep_allocation(VkDevice device, const VkMemoryAllocateInfo &asked, uint32_t heap,
                                       GuestDevice *placing, VkDeviceMemory *pMemory);
    VkResult           refuse_allocation(VkDevice device, const VkMemoryAllocateInfo &asked, uint32_t host_type,
                                         uint32_t heap, VkResult made);
    void               diagnose_refusal(VkDevice device, uint64_t size, uint32_t host_type, uint32_t heap);
    void               probe_every_type(VkDevice device, uint32_t type_count);
    [[nodiscard]] bool place_exported(GuestDevice &device, uint32_t guest_type, uint64_t memory, uint64_t size);

    static constexpr uint64_t guest_semaphore = 1u;

    BudgetedHeap          heap_;
    BlockSource      &blocks_;
    bool backs_with_source(const void *next, VkStructureType external, VkExternalMemoryHandleTypeFlags types) const;
    void for_source(VkDevice device, VkBufferCreateInfo &create, VkExternalMemoryBufferCreateInfo &external);
    bool for_source(VkDevice device, VkImageCreateInfo &create, VkExternalMemoryImageCreateInfo &external);
    void learn_types(VkPhysicalDevice physical);
    uint32_t image_bits(uint32_t host_bits, bool external) const;
    void                               agree_features(VkPhysicalDevice physical, VkFormat format, FormatUsages &usages);
    bool                               format_admits(VkPhysicalDevice physical, VkFormat format, VkImageTiling tiling,
                                                     VkImageUsageFlags usage);
    VkPhysicalDevice bound_device(VkInstance instance);
    VkResult         shader_verdict(VkDevice device, const uint32_t *code, size_t bytes);
    VkResult         stage_verdicts(VkDevice device, const VkPipelineShaderStageCreateInfo *stages, uint32_t count);
    VkResult         pipeline_verdicts(VkDevice device, const VkPipelineCreateInfoKHR *info);
    VkResult         graphics_verdict(VkDevice device, const VkGraphicsPipelineCreateInfo &create);
    VkResult         ray_tracing_verdict(VkDevice device, const VkRayTracingPipelineCreateInfoKHR &create);
    VkResult         library_verdict(const VkPipelineLibraryCreateInfoKHR *linked, VulkanPipelineKind kind);
    void             keep_with(vkproto::HandleKind kind, uint64_t raw, uint64_t detail);
    [[nodiscard]] bool held_with(vkproto::HandleKind kind, uint64_t raw, uint64_t detail) const;
    [[nodiscard]] bool pipeline_is(VkPipeline pipeline, VulkanPipelineKind kind) const;
    [[nodiscard]] bool learn_ray_limits(VkPhysicalDevice physical, uint64_t device);
    VkPhysicalDevice physical_of(uint64_t device) const;
    bool             refuse_addresses(const char *what);
    bool             builds_admitted(VkDevice device, uint32_t count, const VkAccelerationStructureBuildGeometryInfoKHR *infos,
                                     const VkAccelerationStructureBuildRangeInfoKHR *const *ranges);
    void             learn_limits(uint64_t device);
    const PipelineStateBounds &state_of(VkCommandBuffer commandBuffer);
    VkResult         pass_verdict(bool fits, VkRenderPass *pRenderPass);
    VkResult         layout_verdict(VkDevice device, const VkPipelineLayoutCreateInfo &create);
    VkResult         shader_layout_verdict(VkDevice device, const VkPipelineLayoutCreateInfo &create);
    VkResult         execution_layouts_verdict(VkDevice device, const VkIndirectExecutionSetShaderInfoEXT &info);
    VkResult         pass_kept(VkDevice device, Status kept, VkRenderPass *pRenderPass);
    bool             pass_begun(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo &begin);
    bool             bound_for(VkCommandBuffer commandBuffer, BoundPipelines::Action action);
    bool             generated_bound(VkCommandBuffer commandBuffer, const VkGeneratedCommandsInfoEXT &info);
    VkShaderStageFlags stages_of(vkproto::HandleKind kind, uint64_t raw) const;
    VkShaderStageFlags graphics_stages(const VkGraphicsPipelineCreateInfo &create) const;
    VkShaderStageFlags binary_stages(const VkPipelineBinaryCreateInfoKHR &create, uint32_t at) const;
    bool             sets_admitted(VkPipelineLayout layout, const void *next, uint32_t first, const VkDescriptorSet *sets,
                                   uint32_t count, uint32_t offsets, const uint32_t *values);
    uint32_t         sets_in(VkPipelineLayout layout, const void *next) const;
    const VulkanSetLayout *set_layout_in(VkPipelineLayout layout, const void *next, uint32_t set) const;
    bool             offsets_admitted(VkCommandBuffer commandBuffer, VkPipelineLayout layout, const void *next,
                                      uint32_t first, uint32_t count, const uint32_t *indices, const VkDeviceSize *offsets);
    bool             placed(VkCommandBuffer commandBuffer, const VulkanSetLayout *set, uint32_t index, VkDeviceSize offset);
    uint64_t         descriptor_footprint(VkDevice device, VkDescriptorSetLayout made, const VulkanSetLayout &layout);
    bool             samplers_admitted(VkPipelineLayout layout, const void *next, uint32_t set);
    bool             push_admitted(VkCommandBuffer commandBuffer, VkPipelineLayout layout, VkShaderStageFlags stages,
                                   uint32_t offset, uint32_t size);
    VkResult         keep_groups(VkDevice device, bool deferred, VkResult made, uint32_t count,
                                 const VkRayTracingPipelineCreateInfoKHR *infos, VkPipeline *pipelines);
    VkResult         specialization_verdict(VkDevice device, const VkSpecializationInfo *info);
    VkResult         host_copy_verdict(VkHostImageCopyFlags flags, bool regions_fit);
    void             descriptor_written(VkDevice device, const VkDescriptorGetInfoEXT *info, size_t dataSize,
                                        void *pDescriptor);
    bool             subresource_admitted(VkImage image, const VkImageSubresource &subresource);

    static constexpr uint32_t lowest_api_version = 1u << 22;

    static constexpr uint32_t max_memory_types = 32u;

    struct BufferDevice {
        uint64_t buffer_;
        uint64_t device_;
    };

    const HostGpu     *gpu_;
    HostMemorySource  *source_;
    PhysicalDeviceList listed_;
    ExtensionNames     extensions_;
    VkApplicationInfo  application_;
    VkDirectDriverLoadingInfoLUNARG driver_;
    VkDirectDriverLoadingListLUNARG alone_;
    ObjectPool<GuestDevice> devices_;
    HostLifecycleGate *lifecycle_;
    HostObjectRegistry<uint64_t, VulkanObjectKind, uint64_t> handles_;
    mutable BufferDevice buffer_device_;
    EntryOwner           entry_owner_;
    ImportTable     *imports_;
    GuestMemoryTypes types_;
    bool             types_learnt_;
    VulkanSubmitTiming timing_;
    VulkanTemplates      templates_;
    VulkanSetLayouts     layouts_;
    VulkanQueueFamilies  families_;
    VulkanHostWaits      host_waits_;
    MonotonicClock       park_clock_;
    VulkanParkedSubmits  parked_;
    WireReader           frame_;
    uint32_t             frame_command_;
    bool                 framed_;
    bool                 replaying_;
    VkResult             last_submit_;
    GpuWorkWindow        work_window_;
    DriverLog           &lines_;
    VulkanFenceWatch     fence_watch_;
    VulkanSpareFences    spare_fences_;
    SpirvValidator       spirv_;
    IssuedBinaries       issued_;
    VulkanAddresses      addresses_;
    mutable uint64_t     frame_device_ = 0u;
    HostCopyImages       copies_;
    VulkanSparseResources sparse_{blocks_};
    VramBudget           vram_;
    BindableMemory       bindable_;
    AllocationRefusals   allocation_refusals_;
    DedicatedImports     dedicated_;
    VulkanSubmitProgress progress_;
    VulkanTimelineSubmit timeline_submit_;
    VulkanFenceTargets   fence_targets_;
    VulkanTimelineWaits  timeline_waits_;
    mutable VulkanGuard guard_;
    VulkanRobustAccess robust_;
    uint64_t parent_;
    uint64_t created_extensions_;
    uint64_t ran_;
    bool     lost_;
    bool     devices_leaked_;
    PushConstantLayouts push_constants_{blocks_};
    VulkanQueryPools    query_pools_{blocks_};
    ShaderGroupCounts   groups_{blocks_};
    SpecializationEntries specializations_{blocks_};
    ImageSubresources   subresources_{blocks_};
    bool                limits_learnt_ = false;
    size_t              descriptor_bytes_ = 0u;
    PipelineStateBounds state_bounds_;
    BoundDescriptorBuffers bound_buffers_{blocks_};
    RecordedPasses         passes_{blocks_};
    BoundPipelines         bound_{blocks_};
    CommandRanges          ranges_{addresses_, subresources_, query_pools_};
    DynamicBufferRanges    dynamic_ranges_{blocks_, addresses_, layouts_};
};

}

#endif
