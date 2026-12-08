#pragma once


#include <stdint.h>

#include <vulkan/vulkan_core.h>

#include "vk_device_entries.h"
#include "vk_dispatch_server.h"

namespace av::vkproto {

// Concrete ServerDispatch that forwards every command into the host
// Vulkan loader. Use this when the server should drive a real GPU.
// VkAllocationCallbacks parameters are always replaced with nullptr
// — the AV protocol does not forward the client's allocator.
// The loader exports no extension command, so each one calls the entry
// point of the object it is for: the device owning its first parameter,
// or the instance owning it. Nothing is resolved through any other object,
// which may not have enabled the extension or may be gone.
class RealVulkanDispatch : public ServerDispatch {
public:
    void on_vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks*) override {
        ::vkDestroyInstance(instance, nullptr);
    }
    void on_vkDestroyDevice(VkDevice device, const VkAllocationCallbacks*) override {
        ::vkDestroyDevice(device, nullptr);
    }
    void on_vkGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex, VkQueue* pQueue) override {
        ::vkGetDeviceQueue(device, queueFamilyIndex, queueIndex, pQueue);
    }
    VkResult on_vkEnumeratePhysicalDevices(VkInstance instance, uint32_t* pPhysicalDeviceCount, VkPhysicalDevice* pPhysicalDevices) override {
        return ::vkEnumeratePhysicalDevices(instance, pPhysicalDeviceCount, pPhysicalDevices);
    }
    void on_vkGetPhysicalDeviceProperties2(VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties2* pProperties) override {
        ::vkGetPhysicalDeviceProperties2(physicalDevice, pProperties);
    }
    VkResult on_vkCreateInstance(const VkInstanceCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkInstance* pInstance) override {
        return ::vkCreateInstance(pCreateInfo, nullptr, pInstance);
    }
    VkResult on_vkCreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkDevice* pDevice) override {
        return ::vkCreateDevice(physicalDevice, pCreateInfo, nullptr, pDevice);
    }
    void on_vkGetPhysicalDeviceProperties(VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties* pProperties) override {
        ::vkGetPhysicalDeviceProperties(physicalDevice, pProperties);
    }
    void on_vkGetPhysicalDeviceFeatures(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures* pFeatures) override {
        ::vkGetPhysicalDeviceFeatures(physicalDevice, pFeatures);
    }
    void on_vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties* pFormatProperties) override {
        ::vkGetPhysicalDeviceFormatProperties(physicalDevice, format, pFormatProperties);
    }
    VkResult on_vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice physicalDevice, VkFormat format, VkImageType type, VkImageTiling tiling, VkImageUsageFlags usage, VkImageCreateFlags flags, VkImageFormatProperties* pImageFormatProperties) override {
        return ::vkGetPhysicalDeviceImageFormatProperties(physicalDevice, format, type, tiling, usage, flags, pImageFormatProperties);
    }
    void on_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physicalDevice, VkPhysicalDeviceMemoryProperties* pMemoryProperties) override {
        ::vkGetPhysicalDeviceMemoryProperties(physicalDevice, pMemoryProperties);
    }
    void on_vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physicalDevice, uint32_t* pQueueFamilyPropertyCount, VkQueueFamilyProperties* pQueueFamilyProperties) override {
        ::vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, pQueueFamilyPropertyCount, pQueueFamilyProperties);
    }
    void on_vkGetPhysicalDeviceSparseImageFormatProperties(VkPhysicalDevice physicalDevice, VkFormat format, VkImageType type, VkSampleCountFlagBits samples, VkImageUsageFlags usage, VkImageTiling tiling, uint32_t* pPropertyCount, VkSparseImageFormatProperties* pProperties) override {
        ::vkGetPhysicalDeviceSparseImageFormatProperties(physicalDevice, format, type, samples, usage, tiling, pPropertyCount, pProperties);
    }
    VkResult on_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice physicalDevice, const char* pLayerName, uint32_t* pPropertyCount, VkExtensionProperties* pProperties) override {
        return ::vkEnumerateDeviceExtensionProperties(physicalDevice, pLayerName, pPropertyCount, pProperties);
    }
    VkResult on_vkEnumerateDeviceLayerProperties(VkPhysicalDevice physicalDevice, uint32_t* pPropertyCount, VkLayerProperties* pProperties) override {
        return ::vkEnumerateDeviceLayerProperties(physicalDevice, pPropertyCount, pProperties);
    }
    void on_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2* pFeatures) override {
        ::vkGetPhysicalDeviceFeatures2(physicalDevice, pFeatures);
    }
    void on_vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties2* pFormatProperties) override {
        ::vkGetPhysicalDeviceFormatProperties2(physicalDevice, format, pFormatProperties);
    }
    VkResult on_vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceImageFormatInfo2* pImageFormatInfo, VkImageFormatProperties2* pImageFormatProperties) override {
        return ::vkGetPhysicalDeviceImageFormatProperties2(physicalDevice, pImageFormatInfo, pImageFormatProperties);
    }
    void on_vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physicalDevice, VkPhysicalDeviceMemoryProperties2* pMemoryProperties) override {
        ::vkGetPhysicalDeviceMemoryProperties2(physicalDevice, pMemoryProperties);
    }
    void on_vkGetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice physicalDevice, uint32_t* pQueueFamilyPropertyCount, VkQueueFamilyProperties2* pQueueFamilyProperties) override {
        ::vkGetPhysicalDeviceQueueFamilyProperties2(physicalDevice, pQueueFamilyPropertyCount, pQueueFamilyProperties);
    }
    void on_vkGetPhysicalDeviceSparseImageFormatProperties2(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceSparseImageFormatInfo2* pFormatInfo, uint32_t* pPropertyCount, VkSparseImageFormatProperties2* pProperties) override {
        ::vkGetPhysicalDeviceSparseImageFormatProperties2(physicalDevice, pFormatInfo, pPropertyCount, pProperties);
    }
    VkResult on_vkDeviceWaitIdle(VkDevice device) override {
        return ::vkDeviceWaitIdle(device);
    }
    VkResult on_vkQueueWaitIdle(VkQueue queue) override {
        return ::vkQueueWaitIdle(queue);
    }
    VkResult on_vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* pAllocateInfo, const VkAllocationCallbacks*, VkDeviceMemory* pMemory) override {
        return ::vkAllocateMemory(device, pAllocateInfo, nullptr, pMemory);
    }
    void on_vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks*) override {
        ::vkFreeMemory(device, memory, nullptr);
    }
    VkResult on_vkBindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize memoryOffset) override {
        return ::vkBindBufferMemory(device, buffer, memory, memoryOffset);
    }
    VkResult on_vkBindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize memoryOffset) override {
        return ::vkBindImageMemory(device, image, memory, memoryOffset);
    }
    void on_vkGetBufferMemoryRequirements(VkDevice device, VkBuffer buffer, VkMemoryRequirements* pMemoryRequirements) override {
        ::vkGetBufferMemoryRequirements(device, buffer, pMemoryRequirements);
    }
    void on_vkGetImageMemoryRequirements(VkDevice device, VkImage image, VkMemoryRequirements* pMemoryRequirements) override {
        ::vkGetImageMemoryRequirements(device, image, pMemoryRequirements);
    }
    VkResult on_vkCreateBuffer(VkDevice device, const VkBufferCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkBuffer* pBuffer) override {
        return ::vkCreateBuffer(device, pCreateInfo, nullptr, pBuffer);
    }
    void on_vkDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks*) override {
        ::vkDestroyBuffer(device, buffer, nullptr);
    }
    VkResult on_vkCreateImage(VkDevice device, const VkImageCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkImage* pImage) override {
        return ::vkCreateImage(device, pCreateInfo, nullptr, pImage);
    }
    void on_vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks*) override {
        ::vkDestroyImage(device, image, nullptr);
    }
    VkResult on_vkCreateImageView(VkDevice device, const VkImageViewCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkImageView* pView) override {
        return ::vkCreateImageView(device, pCreateInfo, nullptr, pView);
    }
    void on_vkDestroyImageView(VkDevice device, VkImageView imageView, const VkAllocationCallbacks*) override {
        ::vkDestroyImageView(device, imageView, nullptr);
    }
    VkResult on_vkCreateSampler(VkDevice device, const VkSamplerCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkSampler* pSampler) override {
        return ::vkCreateSampler(device, pCreateInfo, nullptr, pSampler);
    }
    void on_vkDestroySampler(VkDevice device, VkSampler sampler, const VkAllocationCallbacks*) override {
        ::vkDestroySampler(device, sampler, nullptr);
    }
    VkResult on_vkCreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkSemaphore* pSemaphore) override {
        return ::vkCreateSemaphore(device, pCreateInfo, nullptr, pSemaphore);
    }
    void on_vkDestroySemaphore(VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks*) override {
        ::vkDestroySemaphore(device, semaphore, nullptr);
    }
    VkResult on_vkCreateFence(VkDevice device, const VkFenceCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkFence* pFence) override {
        return ::vkCreateFence(device, pCreateInfo, nullptr, pFence);
    }
    void on_vkDestroyFence(VkDevice device, VkFence fence, const VkAllocationCallbacks*) override {
        ::vkDestroyFence(device, fence, nullptr);
    }
    VkResult on_vkResetFences(VkDevice device, uint32_t fenceCount, const VkFence* pFences) override {
        return ::vkResetFences(device, fenceCount, pFences);
    }
    VkResult on_vkWaitForFences(VkDevice device, uint32_t fenceCount, const VkFence* pFences, VkBool32 waitAll, uint64_t timeout) override {
        return ::vkWaitForFences(device, fenceCount, pFences, waitAll, timeout);
    }
    VkResult on_vkGetFenceStatus(VkDevice device, VkFence fence) override {
        return ::vkGetFenceStatus(device, fence);
    }
    VkResult on_vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkCommandPool* pCommandPool) override {
        return ::vkCreateCommandPool(device, pCreateInfo, nullptr, pCommandPool);
    }
    void on_vkDestroyCommandPool(VkDevice device, VkCommandPool commandPool, const VkAllocationCallbacks*) override {
        ::vkDestroyCommandPool(device, commandPool, nullptr);
    }
    VkResult on_vkResetCommandPool(VkDevice device, VkCommandPool commandPool, VkCommandPoolResetFlags flags) override {
        return ::vkResetCommandPool(device, commandPool, flags);
    }
    VkResult on_vkBeginCommandBuffer(VkCommandBuffer commandBuffer, const VkCommandBufferBeginInfo* pBeginInfo) override {
        return ::vkBeginCommandBuffer(commandBuffer, pBeginInfo);
    }
    VkResult on_vkEndCommandBuffer(VkCommandBuffer commandBuffer) override {
        return ::vkEndCommandBuffer(commandBuffer);
    }
    VkResult on_vkResetCommandBuffer(VkCommandBuffer commandBuffer, VkCommandBufferResetFlags flags) override {
        return ::vkResetCommandBuffer(commandBuffer, flags);
    }
    void on_vkDestroyShaderModule(VkDevice device, VkShaderModule shaderModule, const VkAllocationCallbacks*) override {
        ::vkDestroyShaderModule(device, shaderModule, nullptr);
    }
    VkResult on_vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkShaderModule* pShaderModule) override {
        return ::vkCreateShaderModule(device, pCreateInfo, nullptr, pShaderModule);
    }
    VkResult on_vkCreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkPipelineLayout* pPipelineLayout) override {
        return ::vkCreatePipelineLayout(device, pCreateInfo, nullptr, pPipelineLayout);
    }
    void on_vkDestroyPipelineLayout(VkDevice device, VkPipelineLayout pipelineLayout, const VkAllocationCallbacks*) override {
        ::vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
    }
    void on_vkDestroyPipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks*) override {
        ::vkDestroyPipeline(device, pipeline, nullptr);
    }
    VkResult on_vkCreatePipelineCache(VkDevice device, const VkPipelineCacheCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkPipelineCache* pPipelineCache) override {
        return ::vkCreatePipelineCache(device, pCreateInfo, nullptr, pPipelineCache);
    }
    void on_vkDestroyPipelineCache(VkDevice device, VkPipelineCache pipelineCache, const VkAllocationCallbacks*) override {
        ::vkDestroyPipelineCache(device, pipelineCache, nullptr);
    }
    VkResult on_vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkRenderPass* pRenderPass) override {
        return ::vkCreateRenderPass(device, pCreateInfo, nullptr, pRenderPass);
    }
    void on_vkDestroyRenderPass(VkDevice device, VkRenderPass renderPass, const VkAllocationCallbacks*) override {
        ::vkDestroyRenderPass(device, renderPass, nullptr);
    }
    VkResult on_vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkFramebuffer* pFramebuffer) override {
        return ::vkCreateFramebuffer(device, pCreateInfo, nullptr, pFramebuffer);
    }
    void on_vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer, const VkAllocationCallbacks*) override {
        ::vkDestroyFramebuffer(device, framebuffer, nullptr);
    }
    VkResult on_vkCreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkDescriptorSetLayout* pSetLayout) override {
        return ::vkCreateDescriptorSetLayout(device, pCreateInfo, nullptr, pSetLayout);
    }
    void on_vkDestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout descriptorSetLayout, const VkAllocationCallbacks*) override {
        ::vkDestroyDescriptorSetLayout(device, descriptorSetLayout, nullptr);
    }
    VkResult on_vkCreateDescriptorPool(VkDevice device, const VkDescriptorPoolCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkDescriptorPool* pDescriptorPool) override {
        return ::vkCreateDescriptorPool(device, pCreateInfo, nullptr, pDescriptorPool);
    }
    void on_vkDestroyDescriptorPool(VkDevice device, VkDescriptorPool descriptorPool, const VkAllocationCallbacks*) override {
        ::vkDestroyDescriptorPool(device, descriptorPool, nullptr);
    }
    void on_vkFreeCommandBuffers(VkDevice device, VkCommandPool commandPool, uint32_t commandBufferCount, const VkCommandBuffer* pCommandBuffers) override {
        ::vkFreeCommandBuffers(device, commandPool, commandBufferCount, pCommandBuffers);
    }
    VkResult on_vkQueueSubmit(VkQueue queue, uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence) override {
        return ::vkQueueSubmit(queue, submitCount, pSubmits, fence);
    }
    void on_vkCmdBindPipeline(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipeline pipeline) override {
        ::vkCmdBindPipeline(commandBuffer, pipelineBindPoint, pipeline);
    }
    void on_vkCmdSetViewport(VkCommandBuffer commandBuffer, uint32_t firstViewport, uint32_t viewportCount, const VkViewport* pViewports) override {
        ::vkCmdSetViewport(commandBuffer, firstViewport, viewportCount, pViewports);
    }
    void on_vkCmdSetScissor(VkCommandBuffer commandBuffer, uint32_t firstScissor, uint32_t scissorCount, const VkRect2D* pScissors) override {
        ::vkCmdSetScissor(commandBuffer, firstScissor, scissorCount, pScissors);
    }
    void on_vkCmdBindVertexBuffers(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount, const VkBuffer* pBuffers, const VkDeviceSize* pOffsets) override {
        ::vkCmdBindVertexBuffers(commandBuffer, firstBinding, bindingCount, pBuffers, pOffsets);
    }
    void on_vkCmdBindIndexBuffer(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, VkIndexType indexType) override {
        ::vkCmdBindIndexBuffer(commandBuffer, buffer, offset, indexType);
    }
    void on_vkCmdBindDescriptorSets(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout, uint32_t firstSet, uint32_t descriptorSetCount, const VkDescriptorSet* pDescriptorSets, uint32_t dynamicOffsetCount, const uint32_t* pDynamicOffsets) override {
        ::vkCmdBindDescriptorSets(commandBuffer, pipelineBindPoint, layout, firstSet, descriptorSetCount, pDescriptorSets, dynamicOffsetCount, pDynamicOffsets);
    }
    void on_vkCmdDraw(VkCommandBuffer commandBuffer, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) override {
        ::vkCmdDraw(commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
    }
    void on_vkCmdDrawIndexed(VkCommandBuffer commandBuffer, uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) override {
        ::vkCmdDrawIndexed(commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
    }
    void on_vkCmdPipelineBarrier(VkCommandBuffer commandBuffer, VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask, VkDependencyFlags dependencyFlags, uint32_t memoryBarrierCount, const VkMemoryBarrier* pMemoryBarriers, uint32_t bufferMemoryBarrierCount, const VkBufferMemoryBarrier* pBufferMemoryBarriers, uint32_t imageMemoryBarrierCount, const VkImageMemoryBarrier* pImageMemoryBarriers) override {
        ::vkCmdPipelineBarrier(commandBuffer, srcStageMask, dstStageMask, dependencyFlags, memoryBarrierCount, pMemoryBarriers, bufferMemoryBarrierCount, pBufferMemoryBarriers, imageMemoryBarrierCount, pImageMemoryBarriers);
    }
    void on_vkCmdCopyBuffer(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkBuffer dstBuffer, uint32_t regionCount, const VkBufferCopy* pRegions) override {
        ::vkCmdCopyBuffer(commandBuffer, srcBuffer, dstBuffer, regionCount, pRegions);
    }
    void on_vkCmdBeginRenderPass(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo* pRenderPassBegin, VkSubpassContents contents) override {
        ::vkCmdBeginRenderPass(commandBuffer, pRenderPassBegin, contents);
    }
    void on_vkCmdEndRenderPass(VkCommandBuffer commandBuffer) override {
        ::vkCmdEndRenderPass(commandBuffer);
    }
    void on_vkCmdNextSubpass(VkCommandBuffer commandBuffer, VkSubpassContents contents) override {
        ::vkCmdNextSubpass(commandBuffer, contents);
    }
    void on_vkCmdPushConstants(VkCommandBuffer commandBuffer, VkPipelineLayout layout, VkShaderStageFlags stageFlags, uint32_t offset, uint32_t size, const void* pValues) override {
        ::vkCmdPushConstants(commandBuffer, layout, stageFlags, offset, size, pValues);
    }
    VkResult on_vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache pipelineCache, uint32_t createInfoCount, const VkGraphicsPipelineCreateInfo* pCreateInfos, const VkAllocationCallbacks*, VkPipeline* pPipelines) override {
        return ::vkCreateGraphicsPipelines(device, pipelineCache, createInfoCount, pCreateInfos, nullptr, pPipelines);
    }
    void on_vkUpdateDescriptorSets(VkDevice device, uint32_t descriptorWriteCount, const VkWriteDescriptorSet* pDescriptorWrites, uint32_t descriptorCopyCount, const VkCopyDescriptorSet* pDescriptorCopies) override {
        ::vkUpdateDescriptorSets(device, descriptorWriteCount, pDescriptorWrites, descriptorCopyCount, pDescriptorCopies);
    }
    VkResult on_vkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* pAllocateInfo, VkCommandBuffer* pCommandBuffers) override {
        return ::vkAllocateCommandBuffers(device, pAllocateInfo, pCommandBuffers);
    }
    VkResult on_vkAllocateDescriptorSets(VkDevice device, const VkDescriptorSetAllocateInfo* pAllocateInfo, VkDescriptorSet* pDescriptorSets) override {
        return ::vkAllocateDescriptorSets(device, pAllocateInfo, pDescriptorSets);
    }
    VkResult on_vkFreeDescriptorSets(VkDevice device, VkDescriptorPool descriptorPool, uint32_t descriptorSetCount, const VkDescriptorSet* pDescriptorSets) override {
        return ::vkFreeDescriptorSets(device, descriptorPool, descriptorSetCount, pDescriptorSets);
    }
    VkResult on_vkCreateComputePipelines(VkDevice device, VkPipelineCache pipelineCache, uint32_t createInfoCount, const VkComputePipelineCreateInfo* pCreateInfos, const VkAllocationCallbacks*, VkPipeline* pPipelines) override {
        return ::vkCreateComputePipelines(device, pipelineCache, createInfoCount, pCreateInfos, nullptr, pPipelines);
    }
    VkResult on_vkResetDescriptorPool(VkDevice device, VkDescriptorPool descriptorPool, VkDescriptorPoolResetFlags flags) override {
        return ::vkResetDescriptorPool(device, descriptorPool, flags);
    }
    VkResult on_vkCreateEvent(VkDevice device, const VkEventCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkEvent* pEvent) override {
        return ::vkCreateEvent(device, pCreateInfo, nullptr, pEvent);
    }
    void on_vkDestroyEvent(VkDevice device, VkEvent event, const VkAllocationCallbacks*) override {
        ::vkDestroyEvent(device, event, nullptr);
    }
    VkResult on_vkGetEventStatus(VkDevice device, VkEvent event) override {
        return ::vkGetEventStatus(device, event);
    }
    VkResult on_vkSetEvent(VkDevice device, VkEvent event) override {
        return ::vkSetEvent(device, event);
    }
    VkResult on_vkResetEvent(VkDevice device, VkEvent event) override {
        return ::vkResetEvent(device, event);
    }
    void on_vkCmdSetEvent(VkCommandBuffer commandBuffer, VkEvent event, VkPipelineStageFlags stageMask) override {
        ::vkCmdSetEvent(commandBuffer, event, stageMask);
    }
    void on_vkCmdResetEvent(VkCommandBuffer commandBuffer, VkEvent event, VkPipelineStageFlags stageMask) override {
        ::vkCmdResetEvent(commandBuffer, event, stageMask);
    }
    void on_vkCmdWaitEvents(VkCommandBuffer commandBuffer, uint32_t eventCount, const VkEvent* pEvents, VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask, uint32_t memoryBarrierCount, const VkMemoryBarrier* pMemoryBarriers, uint32_t bufferMemoryBarrierCount, const VkBufferMemoryBarrier* pBufferMemoryBarriers, uint32_t imageMemoryBarrierCount, const VkImageMemoryBarrier* pImageMemoryBarriers) override {
        ::vkCmdWaitEvents(commandBuffer, eventCount, pEvents, srcStageMask, dstStageMask, memoryBarrierCount, pMemoryBarriers, bufferMemoryBarrierCount, pBufferMemoryBarriers, imageMemoryBarrierCount, pImageMemoryBarriers);
    }
    void on_vkCmdCopyImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkImageCopy* pRegions) override {
        ::vkCmdCopyImage(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout, regionCount, pRegions);
    }
    void on_vkCmdCopyBufferToImage(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkBufferImageCopy* pRegions) override {
        ::vkCmdCopyBufferToImage(commandBuffer, srcBuffer, dstImage, dstImageLayout, regionCount, pRegions);
    }
    void on_vkCmdCopyImageToBuffer(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkBuffer dstBuffer, uint32_t regionCount, const VkBufferImageCopy* pRegions) override {
        ::vkCmdCopyImageToBuffer(commandBuffer, srcImage, srcImageLayout, dstBuffer, regionCount, pRegions);
    }
    void on_vkCmdBlitImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkImageBlit* pRegions, VkFilter filter) override {
        ::vkCmdBlitImage(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout, regionCount, pRegions, filter);
    }
    void on_vkCmdClearColorImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout imageLayout, const VkClearColorValue* pColor, uint32_t rangeCount, const VkImageSubresourceRange* pRanges) override {
        ::vkCmdClearColorImage(commandBuffer, image, imageLayout, pColor, rangeCount, pRanges);
    }
    void on_vkCmdClearDepthStencilImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout imageLayout, const VkClearDepthStencilValue* pDepthStencil, uint32_t rangeCount, const VkImageSubresourceRange* pRanges) override {
        ::vkCmdClearDepthStencilImage(commandBuffer, image, imageLayout, pDepthStencil, rangeCount, pRanges);
    }
    void on_vkCmdClearAttachments(VkCommandBuffer commandBuffer, uint32_t attachmentCount, const VkClearAttachment* pAttachments, uint32_t rectCount, const VkClearRect* pRects) override {
        ::vkCmdClearAttachments(commandBuffer, attachmentCount, pAttachments, rectCount, pRects);
    }
    void on_vkCmdFillBuffer(VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset, VkDeviceSize size, uint32_t data) override {
        ::vkCmdFillBuffer(commandBuffer, dstBuffer, dstOffset, size, data);
    }
    void on_vkCmdUpdateBuffer(VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset, VkDeviceSize dataSize, const void* pData) override {
        ::vkCmdUpdateBuffer(commandBuffer, dstBuffer, dstOffset, dataSize, pData);
    }
    void on_vkCmdSetLineWidth(VkCommandBuffer commandBuffer, float lineWidth) override {
        ::vkCmdSetLineWidth(commandBuffer, lineWidth);
    }
    void on_vkCmdSetDepthBias(VkCommandBuffer commandBuffer, float depthBiasConstantFactor, float depthBiasClamp, float depthBiasSlopeFactor) override {
        ::vkCmdSetDepthBias(commandBuffer, depthBiasConstantFactor, depthBiasClamp, depthBiasSlopeFactor);
    }
    void on_vkCmdSetBlendConstants(VkCommandBuffer commandBuffer, const float* blendConstants) override {
        ::vkCmdSetBlendConstants(commandBuffer, blendConstants);
    }
    void on_vkCmdSetDepthBounds(VkCommandBuffer commandBuffer, float minDepthBounds, float maxDepthBounds) override {
        ::vkCmdSetDepthBounds(commandBuffer, minDepthBounds, maxDepthBounds);
    }
    void on_vkCmdSetStencilCompareMask(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, uint32_t compareMask) override {
        ::vkCmdSetStencilCompareMask(commandBuffer, faceMask, compareMask);
    }
    void on_vkCmdSetStencilWriteMask(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, uint32_t writeMask) override {
        ::vkCmdSetStencilWriteMask(commandBuffer, faceMask, writeMask);
    }
    void on_vkCmdSetStencilReference(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, uint32_t reference) override {
        ::vkCmdSetStencilReference(commandBuffer, faceMask, reference);
    }
    void on_vkCmdDispatch(VkCommandBuffer commandBuffer, uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override {
        ::vkCmdDispatch(commandBuffer, groupCountX, groupCountY, groupCountZ);
    }
    void on_vkCmdDispatchIndirect(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset) override {
        ::vkCmdDispatchIndirect(commandBuffer, buffer, offset);
    }
    void on_vkCmdDrawIndirect(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, uint32_t drawCount, uint32_t stride) override {
        ::vkCmdDrawIndirect(commandBuffer, buffer, offset, drawCount, stride);
    }
    void on_vkCmdDrawIndexedIndirect(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, uint32_t drawCount, uint32_t stride) override {
        ::vkCmdDrawIndexedIndirect(commandBuffer, buffer, offset, drawCount, stride);
    }
    void on_vkCmdExecuteCommands(VkCommandBuffer commandBuffer, uint32_t commandBufferCount, const VkCommandBuffer* pCommandBuffers) override {
        ::vkCmdExecuteCommands(commandBuffer, commandBufferCount, pCommandBuffers);
    }
    VkResult on_vkAcquireNextImage2KHR(VkDevice device, const VkAcquireNextImageInfoKHR* pAcquireInfo, uint32_t* pImageIndex) override {
        const auto resolved = reinterpret_cast<PFN_vkAcquireNextImage2KHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkAcquireNextImage2KHR));
        if (resolved == nullptr) {
            unresolved("vkAcquireNextImage2KHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pAcquireInfo, pImageIndex);
    }
    VkResult on_vkBindBufferMemory2(VkDevice device, uint32_t bindInfoCount, const VkBindBufferMemoryInfo* pBindInfos) override {
        return ::vkBindBufferMemory2(device, bindInfoCount, pBindInfos);
    }
    VkResult on_vkBindImageMemory2(VkDevice device, uint32_t bindInfoCount, const VkBindImageMemoryInfo* pBindInfos) override {
        return ::vkBindImageMemory2(device, bindInfoCount, pBindInfos);
    }
    void on_vkCmdBeginQuery(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query, VkQueryControlFlags flags) override {
        ::vkCmdBeginQuery(commandBuffer, queryPool, query, flags);
    }
    void on_vkCmdBeginRenderPass2(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo* pRenderPassBegin, const VkSubpassBeginInfo* pSubpassBeginInfo) override {
        ::vkCmdBeginRenderPass2(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
    }
    void on_vkCmdBeginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo* pRenderingInfo) override {
        ::vkCmdBeginRendering(commandBuffer, pRenderingInfo);
    }
    void on_vkCmdBindVertexBuffers2(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount, const VkBuffer* pBuffers, const VkDeviceSize* pOffsets, const VkDeviceSize* pSizes, const VkDeviceSize* pStrides) override {
        ::vkCmdBindVertexBuffers2(commandBuffer, firstBinding, bindingCount, pBuffers, pOffsets, pSizes, pStrides);
    }
    void on_vkCmdBlitImage2(VkCommandBuffer commandBuffer, const VkBlitImageInfo2* pBlitImageInfo) override {
        ::vkCmdBlitImage2(commandBuffer, pBlitImageInfo);
    }
    void on_vkCmdCopyBuffer2(VkCommandBuffer commandBuffer, const VkCopyBufferInfo2* pCopyBufferInfo) override {
        ::vkCmdCopyBuffer2(commandBuffer, pCopyBufferInfo);
    }
    void on_vkCmdCopyBufferToImage2(VkCommandBuffer commandBuffer, const VkCopyBufferToImageInfo2* pCopyBufferToImageInfo) override {
        ::vkCmdCopyBufferToImage2(commandBuffer, pCopyBufferToImageInfo);
    }
    void on_vkCmdCopyImage2(VkCommandBuffer commandBuffer, const VkCopyImageInfo2* pCopyImageInfo) override {
        ::vkCmdCopyImage2(commandBuffer, pCopyImageInfo);
    }
    void on_vkCmdCopyImageToBuffer2(VkCommandBuffer commandBuffer, const VkCopyImageToBufferInfo2* pCopyImageToBufferInfo) override {
        ::vkCmdCopyImageToBuffer2(commandBuffer, pCopyImageToBufferInfo);
    }
    void on_vkCmdCopyQueryPoolResults(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t firstQuery, uint32_t queryCount, VkBuffer dstBuffer, VkDeviceSize dstOffset, VkDeviceSize stride, VkQueryResultFlags flags) override {
        ::vkCmdCopyQueryPoolResults(commandBuffer, queryPool, firstQuery, queryCount, dstBuffer, dstOffset, stride, flags);
    }
    void on_vkCmdDispatchBase(VkCommandBuffer commandBuffer, uint32_t baseGroupX, uint32_t baseGroupY, uint32_t baseGroupZ, uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override {
        ::vkCmdDispatchBase(commandBuffer, baseGroupX, baseGroupY, baseGroupZ, groupCountX, groupCountY, groupCountZ);
    }
    void on_vkCmdDrawIndexedIndirectCount(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer, VkDeviceSize countBufferOffset, uint32_t maxDrawCount, uint32_t stride) override {
        ::vkCmdDrawIndexedIndirectCount(commandBuffer, buffer, offset, countBuffer, countBufferOffset, maxDrawCount, stride);
    }
    void on_vkCmdDrawIndirectCount(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer, VkDeviceSize countBufferOffset, uint32_t maxDrawCount, uint32_t stride) override {
        ::vkCmdDrawIndirectCount(commandBuffer, buffer, offset, countBuffer, countBufferOffset, maxDrawCount, stride);
    }
    void on_vkCmdEndQuery(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query) override {
        ::vkCmdEndQuery(commandBuffer, queryPool, query);
    }
    void on_vkCmdEndRenderPass2(VkCommandBuffer commandBuffer, const VkSubpassEndInfo* pSubpassEndInfo) override {
        ::vkCmdEndRenderPass2(commandBuffer, pSubpassEndInfo);
    }
    void on_vkCmdEndRendering(VkCommandBuffer commandBuffer) override {
        ::vkCmdEndRendering(commandBuffer);
    }
    void on_vkCmdNextSubpass2(VkCommandBuffer commandBuffer, const VkSubpassBeginInfo* pSubpassBeginInfo, const VkSubpassEndInfo* pSubpassEndInfo) override {
        ::vkCmdNextSubpass2(commandBuffer, pSubpassBeginInfo, pSubpassEndInfo);
    }
    void on_vkCmdPipelineBarrier2(VkCommandBuffer commandBuffer, const VkDependencyInfo* pDependencyInfo) override {
        ::vkCmdPipelineBarrier2(commandBuffer, pDependencyInfo);
    }
    void on_vkCmdResetEvent2(VkCommandBuffer commandBuffer, VkEvent event, VkPipelineStageFlags2 stageMask) override {
        ::vkCmdResetEvent2(commandBuffer, event, stageMask);
    }
    void on_vkCmdResetQueryPool(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t firstQuery, uint32_t queryCount) override {
        ::vkCmdResetQueryPool(commandBuffer, queryPool, firstQuery, queryCount);
    }
    void on_vkCmdResolveImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkImageResolve* pRegions) override {
        ::vkCmdResolveImage(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout, regionCount, pRegions);
    }
    void on_vkCmdResolveImage2(VkCommandBuffer commandBuffer, const VkResolveImageInfo2* pResolveImageInfo) override {
        ::vkCmdResolveImage2(commandBuffer, pResolveImageInfo);
    }
    void on_vkCmdSetCullMode(VkCommandBuffer commandBuffer, VkCullModeFlags cullMode) override {
        ::vkCmdSetCullMode(commandBuffer, cullMode);
    }
    void on_vkCmdSetDepthBiasEnable(VkCommandBuffer commandBuffer, VkBool32 depthBiasEnable) override {
        ::vkCmdSetDepthBiasEnable(commandBuffer, depthBiasEnable);
    }
    void on_vkCmdSetDepthBoundsTestEnable(VkCommandBuffer commandBuffer, VkBool32 depthBoundsTestEnable) override {
        ::vkCmdSetDepthBoundsTestEnable(commandBuffer, depthBoundsTestEnable);
    }
    void on_vkCmdSetDepthCompareOp(VkCommandBuffer commandBuffer, VkCompareOp depthCompareOp) override {
        ::vkCmdSetDepthCompareOp(commandBuffer, depthCompareOp);
    }
    void on_vkCmdSetDepthTestEnable(VkCommandBuffer commandBuffer, VkBool32 depthTestEnable) override {
        ::vkCmdSetDepthTestEnable(commandBuffer, depthTestEnable);
    }
    void on_vkCmdSetDepthWriteEnable(VkCommandBuffer commandBuffer, VkBool32 depthWriteEnable) override {
        ::vkCmdSetDepthWriteEnable(commandBuffer, depthWriteEnable);
    }
    void on_vkCmdSetDeviceMask(VkCommandBuffer commandBuffer, uint32_t deviceMask) override {
        ::vkCmdSetDeviceMask(commandBuffer, deviceMask);
    }
    void on_vkCmdSetEvent2(VkCommandBuffer commandBuffer, VkEvent event, const VkDependencyInfo* pDependencyInfo) override {
        ::vkCmdSetEvent2(commandBuffer, event, pDependencyInfo);
    }
    void on_vkCmdSetFrontFace(VkCommandBuffer commandBuffer, VkFrontFace frontFace) override {
        ::vkCmdSetFrontFace(commandBuffer, frontFace);
    }
    void on_vkCmdSetPrimitiveRestartEnable(VkCommandBuffer commandBuffer, VkBool32 primitiveRestartEnable) override {
        ::vkCmdSetPrimitiveRestartEnable(commandBuffer, primitiveRestartEnable);
    }
    void on_vkCmdSetPrimitiveTopology(VkCommandBuffer commandBuffer, VkPrimitiveTopology primitiveTopology) override {
        ::vkCmdSetPrimitiveTopology(commandBuffer, primitiveTopology);
    }
    void on_vkCmdSetRasterizerDiscardEnable(VkCommandBuffer commandBuffer, VkBool32 rasterizerDiscardEnable) override {
        ::vkCmdSetRasterizerDiscardEnable(commandBuffer, rasterizerDiscardEnable);
    }
    void on_vkCmdSetScissorWithCount(VkCommandBuffer commandBuffer, uint32_t scissorCount, const VkRect2D* pScissors) override {
        ::vkCmdSetScissorWithCount(commandBuffer, scissorCount, pScissors);
    }
    void on_vkCmdSetStencilOp(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp) override {
        ::vkCmdSetStencilOp(commandBuffer, faceMask, failOp, passOp, depthFailOp, compareOp);
    }
    void on_vkCmdSetStencilTestEnable(VkCommandBuffer commandBuffer, VkBool32 stencilTestEnable) override {
        ::vkCmdSetStencilTestEnable(commandBuffer, stencilTestEnable);
    }
    void on_vkCmdSetViewportWithCount(VkCommandBuffer commandBuffer, uint32_t viewportCount, const VkViewport* pViewports) override {
        ::vkCmdSetViewportWithCount(commandBuffer, viewportCount, pViewports);
    }
    void on_vkCmdWaitEvents2(VkCommandBuffer commandBuffer, uint32_t eventCount, const VkEvent* pEvents, const VkDependencyInfo* pDependencyInfos) override {
        ::vkCmdWaitEvents2(commandBuffer, eventCount, pEvents, pDependencyInfos);
    }
    void on_vkCmdWriteTimestamp(VkCommandBuffer commandBuffer, VkPipelineStageFlagBits pipelineStage, VkQueryPool queryPool, uint32_t query) override {
        ::vkCmdWriteTimestamp(commandBuffer, pipelineStage, queryPool, query);
    }
    void on_vkCmdWriteTimestamp2(VkCommandBuffer commandBuffer, VkPipelineStageFlags2 stage, VkQueryPool queryPool, uint32_t query) override {
        ::vkCmdWriteTimestamp2(commandBuffer, stage, queryPool, query);
    }
    VkResult on_vkCreateBufferView(VkDevice device, const VkBufferViewCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkBufferView* pView) override {
        return ::vkCreateBufferView(device, pCreateInfo, nullptr, pView);
    }
    VkResult on_vkCreateDescriptorUpdateTemplate(VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkDescriptorUpdateTemplate* pDescriptorUpdateTemplate) override {
        return ::vkCreateDescriptorUpdateTemplate(device, pCreateInfo, nullptr, pDescriptorUpdateTemplate);
    }
    VkResult on_vkCreatePrivateDataSlot(VkDevice device, const VkPrivateDataSlotCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkPrivateDataSlot* pPrivateDataSlot) override {
        return ::vkCreatePrivateDataSlot(device, pCreateInfo, nullptr, pPrivateDataSlot);
    }
    VkResult on_vkCreateQueryPool(VkDevice device, const VkQueryPoolCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkQueryPool* pQueryPool) override {
        return ::vkCreateQueryPool(device, pCreateInfo, nullptr, pQueryPool);
    }
    VkResult on_vkCreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2* pCreateInfo, const VkAllocationCallbacks*, VkRenderPass* pRenderPass) override {
        return ::vkCreateRenderPass2(device, pCreateInfo, nullptr, pRenderPass);
    }
    VkResult on_vkCreateSamplerYcbcrConversion(VkDevice device, const VkSamplerYcbcrConversionCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkSamplerYcbcrConversion* pYcbcrConversion) override {
        return ::vkCreateSamplerYcbcrConversion(device, pCreateInfo, nullptr, pYcbcrConversion);
    }
    void on_vkDestroyBufferView(VkDevice device, VkBufferView bufferView, const VkAllocationCallbacks*) override {
        ::vkDestroyBufferView(device, bufferView, nullptr);
    }
    void on_vkDestroyDescriptorUpdateTemplate(VkDevice device, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const VkAllocationCallbacks*) override {
        ::vkDestroyDescriptorUpdateTemplate(device, descriptorUpdateTemplate, nullptr);
    }
    void on_vkDestroyPrivateDataSlot(VkDevice device, VkPrivateDataSlot privateDataSlot, const VkAllocationCallbacks*) override {
        ::vkDestroyPrivateDataSlot(device, privateDataSlot, nullptr);
    }
    void on_vkDestroyQueryPool(VkDevice device, VkQueryPool queryPool, const VkAllocationCallbacks*) override {
        ::vkDestroyQueryPool(device, queryPool, nullptr);
    }
    void on_vkDestroySamplerYcbcrConversion(VkDevice device, VkSamplerYcbcrConversion ycbcrConversion, const VkAllocationCallbacks*) override {
        ::vkDestroySamplerYcbcrConversion(device, ycbcrConversion, nullptr);
    }
    VkResult on_vkEnumeratePhysicalDeviceGroups(VkInstance instance, uint32_t* pPhysicalDeviceGroupCount, VkPhysicalDeviceGroupProperties* pPhysicalDeviceGroupProperties) override {
        return ::vkEnumeratePhysicalDeviceGroups(instance, pPhysicalDeviceGroupCount, pPhysicalDeviceGroupProperties);
    }
    VkResult on_vkFlushMappedMemoryRanges(VkDevice device, uint32_t memoryRangeCount, const VkMappedMemoryRange* pMemoryRanges) override {
        return ::vkFlushMappedMemoryRanges(device, memoryRangeCount, pMemoryRanges);
    }
    VkDeviceAddress on_vkGetBufferDeviceAddress(VkDevice device, const VkBufferDeviceAddressInfo* pInfo) override {
        return ::vkGetBufferDeviceAddress(device, pInfo);
    }
    void on_vkGetBufferMemoryRequirements2(VkDevice device, const VkBufferMemoryRequirementsInfo2* pInfo, VkMemoryRequirements2* pMemoryRequirements) override {
        ::vkGetBufferMemoryRequirements2(device, pInfo, pMemoryRequirements);
    }
    uint64_t on_vkGetBufferOpaqueCaptureAddress(VkDevice device, const VkBufferDeviceAddressInfo* pInfo) override {
        return ::vkGetBufferOpaqueCaptureAddress(device, pInfo);
    }
    void on_vkGetDescriptorSetLayoutSupport(VkDevice device, const VkDescriptorSetLayoutCreateInfo* pCreateInfo, VkDescriptorSetLayoutSupport* pSupport) override {
        ::vkGetDescriptorSetLayoutSupport(device, pCreateInfo, pSupport);
    }
    void on_vkGetDeviceBufferMemoryRequirements(VkDevice device, const VkDeviceBufferMemoryRequirements* pInfo, VkMemoryRequirements2* pMemoryRequirements) override {
        ::vkGetDeviceBufferMemoryRequirements(device, pInfo, pMemoryRequirements);
    }
    void on_vkGetDeviceGroupPeerMemoryFeatures(VkDevice device, uint32_t heapIndex, uint32_t localDeviceIndex, uint32_t remoteDeviceIndex, VkPeerMemoryFeatureFlags* pPeerMemoryFeatures) override {
        ::vkGetDeviceGroupPeerMemoryFeatures(device, heapIndex, localDeviceIndex, remoteDeviceIndex, pPeerMemoryFeatures);
    }
    VkResult on_vkGetDeviceGroupPresentCapabilitiesKHR(VkDevice device, VkDeviceGroupPresentCapabilitiesKHR* pDeviceGroupPresentCapabilities) override {
        const auto resolved = reinterpret_cast<PFN_vkGetDeviceGroupPresentCapabilitiesKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDeviceGroupPresentCapabilitiesKHR));
        if (resolved == nullptr) {
            unresolved("vkGetDeviceGroupPresentCapabilitiesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pDeviceGroupPresentCapabilities);
    }
    VkResult on_vkGetDeviceGroupSurfacePresentModesKHR(VkDevice device, VkSurfaceKHR surface, VkDeviceGroupPresentModeFlagsKHR* pModes) override {
        const auto resolved = reinterpret_cast<PFN_vkGetDeviceGroupSurfacePresentModesKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDeviceGroupSurfacePresentModesKHR));
        if (resolved == nullptr) {
            unresolved("vkGetDeviceGroupSurfacePresentModesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, surface, pModes);
    }
    void on_vkGetDeviceImageMemoryRequirements(VkDevice device, const VkDeviceImageMemoryRequirements* pInfo, VkMemoryRequirements2* pMemoryRequirements) override {
        ::vkGetDeviceImageMemoryRequirements(device, pInfo, pMemoryRequirements);
    }
    void on_vkGetDeviceImageSparseMemoryRequirements(VkDevice device, const VkDeviceImageMemoryRequirements* pInfo, uint32_t* pSparseMemoryRequirementCount, VkSparseImageMemoryRequirements2* pSparseMemoryRequirements) override {
        ::vkGetDeviceImageSparseMemoryRequirements(device, pInfo, pSparseMemoryRequirementCount, pSparseMemoryRequirements);
    }
    void on_vkGetDeviceMemoryCommitment(VkDevice device, VkDeviceMemory memory, VkDeviceSize* pCommittedMemoryInBytes) override {
        ::vkGetDeviceMemoryCommitment(device, memory, pCommittedMemoryInBytes);
    }
    uint64_t on_vkGetDeviceMemoryOpaqueCaptureAddress(VkDevice device, const VkDeviceMemoryOpaqueCaptureAddressInfo* pInfo) override {
        return ::vkGetDeviceMemoryOpaqueCaptureAddress(device, pInfo);
    }
    void on_vkGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* pQueueInfo, VkQueue* pQueue) override {
        ::vkGetDeviceQueue2(device, pQueueInfo, pQueue);
    }
    void on_vkGetImageMemoryRequirements2(VkDevice device, const VkImageMemoryRequirementsInfo2* pInfo, VkMemoryRequirements2* pMemoryRequirements) override {
        ::vkGetImageMemoryRequirements2(device, pInfo, pMemoryRequirements);
    }
    void on_vkGetImageSparseMemoryRequirements(VkDevice device, VkImage image, uint32_t* pSparseMemoryRequirementCount, VkSparseImageMemoryRequirements* pSparseMemoryRequirements) override {
        ::vkGetImageSparseMemoryRequirements(device, image, pSparseMemoryRequirementCount, pSparseMemoryRequirements);
    }
    void on_vkGetImageSparseMemoryRequirements2(VkDevice device, const VkImageSparseMemoryRequirementsInfo2* pInfo, uint32_t* pSparseMemoryRequirementCount, VkSparseImageMemoryRequirements2* pSparseMemoryRequirements) override {
        ::vkGetImageSparseMemoryRequirements2(device, pInfo, pSparseMemoryRequirementCount, pSparseMemoryRequirements);
    }
    void on_vkGetImageSubresourceLayout(VkDevice device, VkImage image, const VkImageSubresource* pSubresource, VkSubresourceLayout* pLayout) override {
        ::vkGetImageSubresourceLayout(device, image, pSubresource, pLayout);
    }
    void on_vkGetPhysicalDeviceExternalBufferProperties(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceExternalBufferInfo* pExternalBufferInfo, VkExternalBufferProperties* pExternalBufferProperties) override {
        ::vkGetPhysicalDeviceExternalBufferProperties(physicalDevice, pExternalBufferInfo, pExternalBufferProperties);
    }
    void on_vkGetPhysicalDeviceExternalFenceProperties(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceExternalFenceInfo* pExternalFenceInfo, VkExternalFenceProperties* pExternalFenceProperties) override {
        ::vkGetPhysicalDeviceExternalFenceProperties(physicalDevice, pExternalFenceInfo, pExternalFenceProperties);
    }
    void on_vkGetPhysicalDeviceExternalSemaphoreProperties(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceExternalSemaphoreInfo* pExternalSemaphoreInfo, VkExternalSemaphoreProperties* pExternalSemaphoreProperties) override {
        ::vkGetPhysicalDeviceExternalSemaphoreProperties(physicalDevice, pExternalSemaphoreInfo, pExternalSemaphoreProperties);
    }
    VkResult on_vkGetPhysicalDevicePresentRectanglesKHR(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface, uint32_t* pRectCount, VkRect2D* pRects) override {
        const auto resolved = reinterpret_cast<PFN_vkGetPhysicalDevicePresentRectanglesKHR>(instance_entry(reinterpret_cast<uint64_t>(physicalDevice), "vkGetPhysicalDevicePresentRectanglesKHR"));
        if (resolved == nullptr) {
            unresolved("vkGetPhysicalDevicePresentRectanglesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(physicalDevice, surface, pRectCount, pRects);
    }
    VkResult on_vkGetPhysicalDeviceToolProperties(VkPhysicalDevice physicalDevice, uint32_t* pToolCount, VkPhysicalDeviceToolProperties* pToolProperties) override {
        return ::vkGetPhysicalDeviceToolProperties(physicalDevice, pToolCount, pToolProperties);
    }
    VkResult on_vkGetPipelineCacheData(VkDevice device, VkPipelineCache pipelineCache, size_t* pDataSize, void* pData) override {
        return ::vkGetPipelineCacheData(device, pipelineCache, pDataSize, pData);
    }
    void on_vkGetPrivateData(VkDevice device, VkObjectType objectType, uint64_t objectHandle, VkPrivateDataSlot privateDataSlot, uint64_t* pData) override {
        ::vkGetPrivateData(device, objectType, objectHandle, privateDataSlot, pData);
    }
    VkResult on_vkGetQueryPoolResults(VkDevice device, VkQueryPool queryPool, uint32_t firstQuery, uint32_t queryCount, size_t dataSize, void* pData, VkDeviceSize stride, VkQueryResultFlags flags) override {
        return ::vkGetQueryPoolResults(device, queryPool, firstQuery, queryCount, dataSize, pData, stride, flags);
    }
    void on_vkGetRenderAreaGranularity(VkDevice device, VkRenderPass renderPass, VkExtent2D* pGranularity) override {
        ::vkGetRenderAreaGranularity(device, renderPass, pGranularity);
    }
    VkResult on_vkGetSemaphoreCounterValue(VkDevice device, VkSemaphore semaphore, uint64_t* pValue) override {
        return ::vkGetSemaphoreCounterValue(device, semaphore, pValue);
    }
    VkResult on_vkInvalidateMappedMemoryRanges(VkDevice device, uint32_t memoryRangeCount, const VkMappedMemoryRange* pMemoryRanges) override {
        return ::vkInvalidateMappedMemoryRanges(device, memoryRangeCount, pMemoryRanges);
    }
    VkResult on_vkMergePipelineCaches(VkDevice device, VkPipelineCache dstCache, uint32_t srcCacheCount, const VkPipelineCache* pSrcCaches) override {
        return ::vkMergePipelineCaches(device, dstCache, srcCacheCount, pSrcCaches);
    }
    VkResult on_vkQueueBindSparse(VkQueue queue, uint32_t bindInfoCount, const VkBindSparseInfo* pBindInfo, VkFence fence) override {
        return ::vkQueueBindSparse(queue, bindInfoCount, pBindInfo, fence);
    }
    VkResult on_vkQueueSubmit2(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2* pSubmits, VkFence fence) override {
        return ::vkQueueSubmit2(queue, submitCount, pSubmits, fence);
    }
    void on_vkResetQueryPool(VkDevice device, VkQueryPool queryPool, uint32_t firstQuery, uint32_t queryCount) override {
        ::vkResetQueryPool(device, queryPool, firstQuery, queryCount);
    }
    VkResult on_vkSetPrivateData(VkDevice device, VkObjectType objectType, uint64_t objectHandle, VkPrivateDataSlot privateDataSlot, uint64_t data) override {
        return ::vkSetPrivateData(device, objectType, objectHandle, privateDataSlot, data);
    }
    VkResult on_vkSignalSemaphore(VkDevice device, const VkSemaphoreSignalInfo* pSignalInfo) override {
        return ::vkSignalSemaphore(device, pSignalInfo);
    }
    void on_vkTrimCommandPool(VkDevice device, VkCommandPool commandPool, VkCommandPoolTrimFlags flags) override {
        ::vkTrimCommandPool(device, commandPool, flags);
    }
    void on_vkUpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet descriptorSet, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const void* pData) override {
        ::vkUpdateDescriptorSetWithTemplate(device, descriptorSet, descriptorUpdateTemplate, pData);
    }
    VkResult on_vkWaitSemaphores(VkDevice device, const VkSemaphoreWaitInfo* pWaitInfo, uint64_t timeout) override {
        return ::vkWaitSemaphores(device, pWaitInfo, timeout);
    }
    void on_vkGetPhysicalDeviceFeatures2KHR(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2* pFeatures) override {
        ::vkGetPhysicalDeviceFeatures2(physicalDevice, pFeatures);
    }
    void on_vkGetPhysicalDeviceFormatProperties2KHR(VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties2* pFormatProperties) override {
        ::vkGetPhysicalDeviceFormatProperties2(physicalDevice, format, pFormatProperties);
    }
    VkResult on_vkGetPhysicalDeviceImageFormatProperties2KHR(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceImageFormatInfo2* pImageFormatInfo, VkImageFormatProperties2* pImageFormatProperties) override {
        return ::vkGetPhysicalDeviceImageFormatProperties2(physicalDevice, pImageFormatInfo, pImageFormatProperties);
    }
    void on_vkGetPhysicalDeviceMemoryProperties2KHR(VkPhysicalDevice physicalDevice, VkPhysicalDeviceMemoryProperties2* pMemoryProperties) override {
        ::vkGetPhysicalDeviceMemoryProperties2(physicalDevice, pMemoryProperties);
    }
    void on_vkGetPhysicalDeviceProperties2KHR(VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties2* pProperties) override {
        ::vkGetPhysicalDeviceProperties2(physicalDevice, pProperties);
    }
    void on_vkGetPhysicalDeviceQueueFamilyProperties2KHR(VkPhysicalDevice physicalDevice, uint32_t* pQueueFamilyPropertyCount, VkQueueFamilyProperties2* pQueueFamilyProperties) override {
        ::vkGetPhysicalDeviceQueueFamilyProperties2(physicalDevice, pQueueFamilyPropertyCount, pQueueFamilyProperties);
    }
    void on_vkGetPhysicalDeviceSparseImageFormatProperties2KHR(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceSparseImageFormatInfo2* pFormatInfo, uint32_t* pPropertyCount, VkSparseImageFormatProperties2* pProperties) override {
        ::vkGetPhysicalDeviceSparseImageFormatProperties2(physicalDevice, pFormatInfo, pPropertyCount, pProperties);
    }
    VkResult on_vkBindBufferMemory2KHR(VkDevice device, uint32_t bindInfoCount, const VkBindBufferMemoryInfo* pBindInfos) override {
        return ::vkBindBufferMemory2(device, bindInfoCount, pBindInfos);
    }
    VkResult on_vkBindImageMemory2KHR(VkDevice device, uint32_t bindInfoCount, const VkBindImageMemoryInfo* pBindInfos) override {
        return ::vkBindImageMemory2(device, bindInfoCount, pBindInfos);
    }
    void on_vkGetBufferMemoryRequirements2KHR(VkDevice device, const VkBufferMemoryRequirementsInfo2* pInfo, VkMemoryRequirements2* pMemoryRequirements) override {
        ::vkGetBufferMemoryRequirements2(device, pInfo, pMemoryRequirements);
    }
    void on_vkGetImageMemoryRequirements2KHR(VkDevice device, const VkImageMemoryRequirementsInfo2* pInfo, VkMemoryRequirements2* pMemoryRequirements) override {
        ::vkGetImageMemoryRequirements2(device, pInfo, pMemoryRequirements);
    }
    void on_vkGetImageSparseMemoryRequirements2KHR(VkDevice device, const VkImageSparseMemoryRequirementsInfo2* pInfo, uint32_t* pSparseMemoryRequirementCount, VkSparseImageMemoryRequirements2* pSparseMemoryRequirements) override {
        ::vkGetImageSparseMemoryRequirements2(device, pInfo, pSparseMemoryRequirementCount, pSparseMemoryRequirements);
    }
    void on_vkCmdBeginRenderPass2KHR(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo* pRenderPassBegin, const VkSubpassBeginInfo* pSubpassBeginInfo) override {
        ::vkCmdBeginRenderPass2(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
    }
    void on_vkCmdBeginRenderingKHR(VkCommandBuffer commandBuffer, const VkRenderingInfo* pRenderingInfo) override {
        ::vkCmdBeginRendering(commandBuffer, pRenderingInfo);
    }
    void on_vkCmdBlitImage2KHR(VkCommandBuffer commandBuffer, const VkBlitImageInfo2* pBlitImageInfo) override {
        ::vkCmdBlitImage2(commandBuffer, pBlitImageInfo);
    }
    void on_vkCmdCopyBuffer2KHR(VkCommandBuffer commandBuffer, const VkCopyBufferInfo2* pCopyBufferInfo) override {
        ::vkCmdCopyBuffer2(commandBuffer, pCopyBufferInfo);
    }
    void on_vkCmdCopyBufferToImage2KHR(VkCommandBuffer commandBuffer, const VkCopyBufferToImageInfo2* pCopyBufferToImageInfo) override {
        ::vkCmdCopyBufferToImage2(commandBuffer, pCopyBufferToImageInfo);
    }
    void on_vkCmdCopyImage2KHR(VkCommandBuffer commandBuffer, const VkCopyImageInfo2* pCopyImageInfo) override {
        ::vkCmdCopyImage2(commandBuffer, pCopyImageInfo);
    }
    void on_vkCmdCopyImageToBuffer2KHR(VkCommandBuffer commandBuffer, const VkCopyImageToBufferInfo2* pCopyImageToBufferInfo) override {
        ::vkCmdCopyImageToBuffer2(commandBuffer, pCopyImageToBufferInfo);
    }
    void on_vkCmdDispatchBaseKHR(VkCommandBuffer commandBuffer, uint32_t baseGroupX, uint32_t baseGroupY, uint32_t baseGroupZ, uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override {
        ::vkCmdDispatchBase(commandBuffer, baseGroupX, baseGroupY, baseGroupZ, groupCountX, groupCountY, groupCountZ);
    }
    void on_vkCmdDrawIndexedIndirectCountKHR(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer, VkDeviceSize countBufferOffset, uint32_t maxDrawCount, uint32_t stride) override {
        ::vkCmdDrawIndexedIndirectCount(commandBuffer, buffer, offset, countBuffer, countBufferOffset, maxDrawCount, stride);
    }
    void on_vkCmdDrawIndirectCountKHR(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer, VkDeviceSize countBufferOffset, uint32_t maxDrawCount, uint32_t stride) override {
        ::vkCmdDrawIndirectCount(commandBuffer, buffer, offset, countBuffer, countBufferOffset, maxDrawCount, stride);
    }
    void on_vkCmdEndRenderPass2KHR(VkCommandBuffer commandBuffer, const VkSubpassEndInfo* pSubpassEndInfo) override {
        ::vkCmdEndRenderPass2(commandBuffer, pSubpassEndInfo);
    }
    void on_vkCmdEndRenderingKHR(VkCommandBuffer commandBuffer) override {
        ::vkCmdEndRendering(commandBuffer);
    }
    void on_vkCmdNextSubpass2KHR(VkCommandBuffer commandBuffer, const VkSubpassBeginInfo* pSubpassBeginInfo, const VkSubpassEndInfo* pSubpassEndInfo) override {
        ::vkCmdNextSubpass2(commandBuffer, pSubpassBeginInfo, pSubpassEndInfo);
    }
    void on_vkCmdPipelineBarrier2KHR(VkCommandBuffer commandBuffer, const VkDependencyInfo* pDependencyInfo) override {
        ::vkCmdPipelineBarrier2(commandBuffer, pDependencyInfo);
    }
    void on_vkCmdPushDescriptorSetWithTemplateKHR(VkCommandBuffer commandBuffer, VkDescriptorUpdateTemplate descriptorUpdateTemplate, VkPipelineLayout layout, uint32_t set, const void* pData) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdPushDescriptorSetWithTemplateKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdPushDescriptorSetWithTemplateKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdPushDescriptorSetWithTemplateKHR");
            return;
        }
        resolved(commandBuffer, descriptorUpdateTemplate, layout, set, pData);
    }
    void on_vkCmdResetEvent2KHR(VkCommandBuffer commandBuffer, VkEvent event, VkPipelineStageFlags2 stageMask) override {
        ::vkCmdResetEvent2(commandBuffer, event, stageMask);
    }
    void on_vkCmdResolveImage2KHR(VkCommandBuffer commandBuffer, const VkResolveImageInfo2* pResolveImageInfo) override {
        ::vkCmdResolveImage2(commandBuffer, pResolveImageInfo);
    }
    void on_vkCmdSetDeviceMaskKHR(VkCommandBuffer commandBuffer, uint32_t deviceMask) override {
        ::vkCmdSetDeviceMask(commandBuffer, deviceMask);
    }
    void on_vkCmdSetEvent2KHR(VkCommandBuffer commandBuffer, VkEvent event, const VkDependencyInfo* pDependencyInfo) override {
        ::vkCmdSetEvent2(commandBuffer, event, pDependencyInfo);
    }
    void on_vkCmdWaitEvents2KHR(VkCommandBuffer commandBuffer, uint32_t eventCount, const VkEvent* pEvents, const VkDependencyInfo* pDependencyInfos) override {
        ::vkCmdWaitEvents2(commandBuffer, eventCount, pEvents, pDependencyInfos);
    }
    void on_vkCmdWriteTimestamp2KHR(VkCommandBuffer commandBuffer, VkPipelineStageFlags2 stage, VkQueryPool queryPool, uint32_t query) override {
        ::vkCmdWriteTimestamp2(commandBuffer, stage, queryPool, query);
    }
    VkResult on_vkCreateDescriptorUpdateTemplateKHR(VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkDescriptorUpdateTemplate* pDescriptorUpdateTemplate) override {
        return ::vkCreateDescriptorUpdateTemplate(device, pCreateInfo, nullptr, pDescriptorUpdateTemplate);
    }
    VkResult on_vkCreateRenderPass2KHR(VkDevice device, const VkRenderPassCreateInfo2* pCreateInfo, const VkAllocationCallbacks*, VkRenderPass* pRenderPass) override {
        return ::vkCreateRenderPass2(device, pCreateInfo, nullptr, pRenderPass);
    }
    VkResult on_vkCreateSamplerYcbcrConversionKHR(VkDevice device, const VkSamplerYcbcrConversionCreateInfo* pCreateInfo, const VkAllocationCallbacks*, VkSamplerYcbcrConversion* pYcbcrConversion) override {
        return ::vkCreateSamplerYcbcrConversion(device, pCreateInfo, nullptr, pYcbcrConversion);
    }
    void on_vkDestroyDescriptorUpdateTemplateKHR(VkDevice device, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const VkAllocationCallbacks*) override {
        ::vkDestroyDescriptorUpdateTemplate(device, descriptorUpdateTemplate, nullptr);
    }
    void on_vkDestroySamplerYcbcrConversionKHR(VkDevice device, VkSamplerYcbcrConversion ycbcrConversion, const VkAllocationCallbacks*) override {
        ::vkDestroySamplerYcbcrConversion(device, ycbcrConversion, nullptr);
    }
    VkResult on_vkEnumeratePhysicalDeviceGroupsKHR(VkInstance instance, uint32_t* pPhysicalDeviceGroupCount, VkPhysicalDeviceGroupProperties* pPhysicalDeviceGroupProperties) override {
        return ::vkEnumeratePhysicalDeviceGroups(instance, pPhysicalDeviceGroupCount, pPhysicalDeviceGroupProperties);
    }
    VkDeviceAddress on_vkGetBufferDeviceAddressKHR(VkDevice device, const VkBufferDeviceAddressInfo* pInfo) override {
        return ::vkGetBufferDeviceAddress(device, pInfo);
    }
    uint64_t on_vkGetBufferOpaqueCaptureAddressKHR(VkDevice device, const VkBufferDeviceAddressInfo* pInfo) override {
        return ::vkGetBufferOpaqueCaptureAddress(device, pInfo);
    }
    void on_vkGetDescriptorSetLayoutSupportKHR(VkDevice device, const VkDescriptorSetLayoutCreateInfo* pCreateInfo, VkDescriptorSetLayoutSupport* pSupport) override {
        ::vkGetDescriptorSetLayoutSupport(device, pCreateInfo, pSupport);
    }
    void on_vkGetDeviceBufferMemoryRequirementsKHR(VkDevice device, const VkDeviceBufferMemoryRequirements* pInfo, VkMemoryRequirements2* pMemoryRequirements) override {
        ::vkGetDeviceBufferMemoryRequirements(device, pInfo, pMemoryRequirements);
    }
    void on_vkGetDeviceGroupPeerMemoryFeaturesKHR(VkDevice device, uint32_t heapIndex, uint32_t localDeviceIndex, uint32_t remoteDeviceIndex, VkPeerMemoryFeatureFlags* pPeerMemoryFeatures) override {
        ::vkGetDeviceGroupPeerMemoryFeatures(device, heapIndex, localDeviceIndex, remoteDeviceIndex, pPeerMemoryFeatures);
    }
    void on_vkGetDeviceImageMemoryRequirementsKHR(VkDevice device, const VkDeviceImageMemoryRequirements* pInfo, VkMemoryRequirements2* pMemoryRequirements) override {
        ::vkGetDeviceImageMemoryRequirements(device, pInfo, pMemoryRequirements);
    }
    void on_vkGetDeviceImageSparseMemoryRequirementsKHR(VkDevice device, const VkDeviceImageMemoryRequirements* pInfo, uint32_t* pSparseMemoryRequirementCount, VkSparseImageMemoryRequirements2* pSparseMemoryRequirements) override {
        ::vkGetDeviceImageSparseMemoryRequirements(device, pInfo, pSparseMemoryRequirementCount, pSparseMemoryRequirements);
    }
    uint64_t on_vkGetDeviceMemoryOpaqueCaptureAddressKHR(VkDevice device, const VkDeviceMemoryOpaqueCaptureAddressInfo* pInfo) override {
        return ::vkGetDeviceMemoryOpaqueCaptureAddress(device, pInfo);
    }
    void on_vkGetPhysicalDeviceExternalBufferPropertiesKHR(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceExternalBufferInfo* pExternalBufferInfo, VkExternalBufferProperties* pExternalBufferProperties) override {
        ::vkGetPhysicalDeviceExternalBufferProperties(physicalDevice, pExternalBufferInfo, pExternalBufferProperties);
    }
    void on_vkGetPhysicalDeviceExternalFencePropertiesKHR(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceExternalFenceInfo* pExternalFenceInfo, VkExternalFenceProperties* pExternalFenceProperties) override {
        ::vkGetPhysicalDeviceExternalFenceProperties(physicalDevice, pExternalFenceInfo, pExternalFenceProperties);
    }
    void on_vkGetPhysicalDeviceExternalSemaphorePropertiesKHR(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceExternalSemaphoreInfo* pExternalSemaphoreInfo, VkExternalSemaphoreProperties* pExternalSemaphoreProperties) override {
        ::vkGetPhysicalDeviceExternalSemaphoreProperties(physicalDevice, pExternalSemaphoreInfo, pExternalSemaphoreProperties);
    }
    VkResult on_vkGetSemaphoreCounterValueKHR(VkDevice device, VkSemaphore semaphore, uint64_t* pValue) override {
        return ::vkGetSemaphoreCounterValue(device, semaphore, pValue);
    }
    VkResult on_vkQueueSubmit2KHR(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2* pSubmits, VkFence fence) override {
        return ::vkQueueSubmit2(queue, submitCount, pSubmits, fence);
    }
    VkResult on_vkSignalSemaphoreKHR(VkDevice device, const VkSemaphoreSignalInfo* pSignalInfo) override {
        return ::vkSignalSemaphore(device, pSignalInfo);
    }
    void on_vkTrimCommandPoolKHR(VkDevice device, VkCommandPool commandPool, VkCommandPoolTrimFlags flags) override {
        ::vkTrimCommandPool(device, commandPool, flags);
    }
    void on_vkUpdateDescriptorSetWithTemplateKHR(VkDevice device, VkDescriptorSet descriptorSet, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const void* pData) override {
        ::vkUpdateDescriptorSetWithTemplate(device, descriptorSet, descriptorUpdateTemplate, pData);
    }
    VkResult on_vkWaitSemaphoresKHR(VkDevice device, const VkSemaphoreWaitInfo* pWaitInfo, uint64_t timeout) override {
        return ::vkWaitSemaphores(device, pWaitInfo, timeout);
    }
    void on_vkCmdBeginConditionalRenderingEXT(VkCommandBuffer commandBuffer, const VkConditionalRenderingBeginInfoEXT* pConditionalRenderingBegin) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBeginConditionalRenderingEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBeginConditionalRenderingEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdBeginConditionalRenderingEXT");
            return;
        }
        resolved(commandBuffer, pConditionalRenderingBegin);
    }
    void on_vkCmdEndConditionalRenderingEXT(VkCommandBuffer commandBuffer) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdEndConditionalRenderingEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdEndConditionalRenderingEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdEndConditionalRenderingEXT");
            return;
        }
        resolved(commandBuffer);
    }
    void on_vkCmdSetColorWriteEnableEXT(VkCommandBuffer commandBuffer, uint32_t attachmentCount, const VkBool32* pColorWriteEnables) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetColorWriteEnableEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetColorWriteEnableEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetColorWriteEnableEXT");
            return;
        }
        resolved(commandBuffer, attachmentCount, pColorWriteEnables);
    }
    void on_vkCmdSetDepthBiasEnableEXT(VkCommandBuffer commandBuffer, VkBool32 depthBiasEnable) override {
        ::vkCmdSetDepthBiasEnable(commandBuffer, depthBiasEnable);
    }
    void on_vkCmdSetLogicOpEXT(VkCommandBuffer commandBuffer, VkLogicOp logicOp) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetLogicOpEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetLogicOpEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetLogicOpEXT");
            return;
        }
        resolved(commandBuffer, logicOp);
    }
    void on_vkCmdSetPatchControlPointsEXT(VkCommandBuffer commandBuffer, uint32_t patchControlPoints) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetPatchControlPointsEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetPatchControlPointsEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetPatchControlPointsEXT");
            return;
        }
        resolved(commandBuffer, patchControlPoints);
    }
    void on_vkCmdSetPrimitiveRestartEnableEXT(VkCommandBuffer commandBuffer, VkBool32 primitiveRestartEnable) override {
        ::vkCmdSetPrimitiveRestartEnable(commandBuffer, primitiveRestartEnable);
    }
    void on_vkCmdSetRasterizerDiscardEnableEXT(VkCommandBuffer commandBuffer, VkBool32 rasterizerDiscardEnable) override {
        ::vkCmdSetRasterizerDiscardEnable(commandBuffer, rasterizerDiscardEnable);
    }
    void on_vkCmdSetVertexInputEXT(VkCommandBuffer commandBuffer, uint32_t vertexBindingDescriptionCount, const VkVertexInputBindingDescription2EXT* pVertexBindingDescriptions, uint32_t vertexAttributeDescriptionCount, const VkVertexInputAttributeDescription2EXT* pVertexAttributeDescriptions) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetVertexInputEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetVertexInputEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetVertexInputEXT");
            return;
        }
        resolved(commandBuffer, vertexBindingDescriptionCount, pVertexBindingDescriptions, vertexAttributeDescriptionCount, pVertexAttributeDescriptions);
    }
    VkResult on_vkBuildAccelerationStructuresKHR(VkDevice device, VkDeferredOperationKHR deferredOperation, uint32_t infoCount, const VkAccelerationStructureBuildGeometryInfoKHR* pInfos, const VkAccelerationStructureBuildRangeInfoKHR** ppBuildRangeInfos) override {
        const auto resolved = reinterpret_cast<PFN_vkBuildAccelerationStructuresKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkBuildAccelerationStructuresKHR));
        if (resolved == nullptr) {
            unresolved("vkBuildAccelerationStructuresKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, deferredOperation, infoCount, pInfos, ppBuildRangeInfos);
    }
    void on_vkCmdBindDescriptorBufferEmbeddedSamplersEXT(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout, uint32_t set) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBindDescriptorBufferEmbeddedSamplersEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBindDescriptorBufferEmbeddedSamplersEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdBindDescriptorBufferEmbeddedSamplersEXT");
            return;
        }
        resolved(commandBuffer, pipelineBindPoint, layout, set);
    }
    void on_vkCmdBindDescriptorBuffersEXT(VkCommandBuffer commandBuffer, uint32_t bufferCount, const VkDescriptorBufferBindingInfoEXT* pBindingInfos) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBindDescriptorBuffersEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBindDescriptorBuffersEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdBindDescriptorBuffersEXT");
            return;
        }
        resolved(commandBuffer, bufferCount, pBindingInfos);
    }
    void on_vkCmdBindShadersEXT(VkCommandBuffer commandBuffer, uint32_t stageCount, const VkShaderStageFlagBits* pStages, const VkShaderEXT* pShaders) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBindShadersEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBindShadersEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdBindShadersEXT");
            return;
        }
        resolved(commandBuffer, stageCount, pStages, pShaders);
    }
    void on_vkCmdBindVertexBuffers2EXT(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount, const VkBuffer* pBuffers, const VkDeviceSize* pOffsets, const VkDeviceSize* pSizes, const VkDeviceSize* pStrides) override {
        ::vkCmdBindVertexBuffers2(commandBuffer, firstBinding, bindingCount, pBuffers, pOffsets, pSizes, pStrides);
    }
    void on_vkCmdBuildAccelerationStructuresIndirectKHR(VkCommandBuffer commandBuffer, uint32_t infoCount, const VkAccelerationStructureBuildGeometryInfoKHR* pInfos, const VkDeviceAddress* pIndirectDeviceAddresses, const uint32_t* pIndirectStrides, const uint32_t** ppMaxPrimitiveCounts) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresIndirectKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBuildAccelerationStructuresIndirectKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdBuildAccelerationStructuresIndirectKHR");
            return;
        }
        resolved(commandBuffer, infoCount, pInfos, pIndirectDeviceAddresses, pIndirectStrides, ppMaxPrimitiveCounts);
    }
    void on_vkCmdBuildAccelerationStructuresKHR(VkCommandBuffer commandBuffer, uint32_t infoCount, const VkAccelerationStructureBuildGeometryInfoKHR* pInfos, const VkAccelerationStructureBuildRangeInfoKHR** ppBuildRangeInfos) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBuildAccelerationStructuresKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdBuildAccelerationStructuresKHR");
            return;
        }
        resolved(commandBuffer, infoCount, pInfos, ppBuildRangeInfos);
    }
    void on_vkCmdCopyAccelerationStructureKHR(VkCommandBuffer commandBuffer, const VkCopyAccelerationStructureInfoKHR* pInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdCopyAccelerationStructureKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdCopyAccelerationStructureKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdCopyAccelerationStructureKHR");
            return;
        }
        resolved(commandBuffer, pInfo);
    }
    void on_vkCmdCopyAccelerationStructureToMemoryKHR(VkCommandBuffer commandBuffer, const VkCopyAccelerationStructureToMemoryInfoKHR* pInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdCopyAccelerationStructureToMemoryKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdCopyAccelerationStructureToMemoryKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdCopyAccelerationStructureToMemoryKHR");
            return;
        }
        resolved(commandBuffer, pInfo);
    }
    void on_vkCmdCopyMemoryToAccelerationStructureKHR(VkCommandBuffer commandBuffer, const VkCopyMemoryToAccelerationStructureInfoKHR* pInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdCopyMemoryToAccelerationStructureKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdCopyMemoryToAccelerationStructureKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdCopyMemoryToAccelerationStructureKHR");
            return;
        }
        resolved(commandBuffer, pInfo);
    }
    void on_vkCmdDrawMeshTasksEXT(VkCommandBuffer commandBuffer, uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdDrawMeshTasksEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdDrawMeshTasksEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdDrawMeshTasksEXT");
            return;
        }
        resolved(commandBuffer, groupCountX, groupCountY, groupCountZ);
    }
    void on_vkCmdDrawMeshTasksIndirectCountEXT(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer, VkDeviceSize countBufferOffset, uint32_t maxDrawCount, uint32_t stride) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdDrawMeshTasksIndirectCountEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdDrawMeshTasksIndirectCountEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdDrawMeshTasksIndirectCountEXT");
            return;
        }
        resolved(commandBuffer, buffer, offset, countBuffer, countBufferOffset, maxDrawCount, stride);
    }
    void on_vkCmdDrawMeshTasksIndirectEXT(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, uint32_t drawCount, uint32_t stride) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdDrawMeshTasksIndirectEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdDrawMeshTasksIndirectEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdDrawMeshTasksIndirectEXT");
            return;
        }
        resolved(commandBuffer, buffer, offset, drawCount, stride);
    }
    void on_vkCmdPushDescriptorSetKHR(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout, uint32_t set, uint32_t descriptorWriteCount, const VkWriteDescriptorSet* pDescriptorWrites) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdPushDescriptorSetKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdPushDescriptorSetKHR");
            return;
        }
        resolved(commandBuffer, pipelineBindPoint, layout, set, descriptorWriteCount, pDescriptorWrites);
    }
    void on_vkCmdSetAlphaToCoverageEnableEXT(VkCommandBuffer commandBuffer, VkBool32 alphaToCoverageEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetAlphaToCoverageEnableEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetAlphaToCoverageEnableEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetAlphaToCoverageEnableEXT");
            return;
        }
        resolved(commandBuffer, alphaToCoverageEnable);
    }
    void on_vkCmdSetAlphaToOneEnableEXT(VkCommandBuffer commandBuffer, VkBool32 alphaToOneEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetAlphaToOneEnableEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetAlphaToOneEnableEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetAlphaToOneEnableEXT");
            return;
        }
        resolved(commandBuffer, alphaToOneEnable);
    }
    void on_vkCmdSetColorBlendAdvancedEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment, uint32_t attachmentCount, const VkColorBlendAdvancedEXT* pColorBlendAdvanced) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetColorBlendAdvancedEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetColorBlendAdvancedEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetColorBlendAdvancedEXT");
            return;
        }
        resolved(commandBuffer, firstAttachment, attachmentCount, pColorBlendAdvanced);
    }
    void on_vkCmdSetColorBlendEnableEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment, uint32_t attachmentCount, const VkBool32* pColorBlendEnables) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetColorBlendEnableEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetColorBlendEnableEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetColorBlendEnableEXT");
            return;
        }
        resolved(commandBuffer, firstAttachment, attachmentCount, pColorBlendEnables);
    }
    void on_vkCmdSetColorBlendEquationEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment, uint32_t attachmentCount, const VkColorBlendEquationEXT* pColorBlendEquations) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetColorBlendEquationEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetColorBlendEquationEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetColorBlendEquationEXT");
            return;
        }
        resolved(commandBuffer, firstAttachment, attachmentCount, pColorBlendEquations);
    }
    void on_vkCmdSetColorWriteMaskEXT(VkCommandBuffer commandBuffer, uint32_t firstAttachment, uint32_t attachmentCount, const VkColorComponentFlags* pColorWriteMasks) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetColorWriteMaskEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetColorWriteMaskEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetColorWriteMaskEXT");
            return;
        }
        resolved(commandBuffer, firstAttachment, attachmentCount, pColorWriteMasks);
    }
    void on_vkCmdSetConservativeRasterizationModeEXT(VkCommandBuffer commandBuffer, VkConservativeRasterizationModeEXT conservativeRasterizationMode) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetConservativeRasterizationModeEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetConservativeRasterizationModeEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetConservativeRasterizationModeEXT");
            return;
        }
        resolved(commandBuffer, conservativeRasterizationMode);
    }
    void on_vkCmdSetCoverageModulationModeNV(VkCommandBuffer commandBuffer, VkCoverageModulationModeNV coverageModulationMode) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetCoverageModulationModeNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetCoverageModulationModeNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetCoverageModulationModeNV");
            return;
        }
        resolved(commandBuffer, coverageModulationMode);
    }
    void on_vkCmdSetCoverageModulationTableEnableNV(VkCommandBuffer commandBuffer, VkBool32 coverageModulationTableEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetCoverageModulationTableEnableNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetCoverageModulationTableEnableNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetCoverageModulationTableEnableNV");
            return;
        }
        resolved(commandBuffer, coverageModulationTableEnable);
    }
    void on_vkCmdSetCoverageModulationTableNV(VkCommandBuffer commandBuffer, uint32_t coverageModulationTableCount, const float* pCoverageModulationTable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetCoverageModulationTableNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetCoverageModulationTableNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetCoverageModulationTableNV");
            return;
        }
        resolved(commandBuffer, coverageModulationTableCount, pCoverageModulationTable);
    }
    void on_vkCmdSetCoverageReductionModeNV(VkCommandBuffer commandBuffer, VkCoverageReductionModeNV coverageReductionMode) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetCoverageReductionModeNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetCoverageReductionModeNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetCoverageReductionModeNV");
            return;
        }
        resolved(commandBuffer, coverageReductionMode);
    }
    void on_vkCmdSetCoverageToColorEnableNV(VkCommandBuffer commandBuffer, VkBool32 coverageToColorEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetCoverageToColorEnableNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetCoverageToColorEnableNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetCoverageToColorEnableNV");
            return;
        }
        resolved(commandBuffer, coverageToColorEnable);
    }
    void on_vkCmdSetCoverageToColorLocationNV(VkCommandBuffer commandBuffer, uint32_t coverageToColorLocation) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetCoverageToColorLocationNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetCoverageToColorLocationNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetCoverageToColorLocationNV");
            return;
        }
        resolved(commandBuffer, coverageToColorLocation);
    }
    void on_vkCmdSetCullModeEXT(VkCommandBuffer commandBuffer, VkCullModeFlags cullMode) override {
        ::vkCmdSetCullMode(commandBuffer, cullMode);
    }
    void on_vkCmdSetDepthBoundsTestEnableEXT(VkCommandBuffer commandBuffer, VkBool32 depthBoundsTestEnable) override {
        ::vkCmdSetDepthBoundsTestEnable(commandBuffer, depthBoundsTestEnable);
    }
    void on_vkCmdSetDepthClampEnableEXT(VkCommandBuffer commandBuffer, VkBool32 depthClampEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetDepthClampEnableEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetDepthClampEnableEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetDepthClampEnableEXT");
            return;
        }
        resolved(commandBuffer, depthClampEnable);
    }
    void on_vkCmdSetDepthClampRangeEXT(VkCommandBuffer commandBuffer, VkDepthClampModeEXT depthClampMode, const VkDepthClampRangeEXT* pDepthClampRange) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetDepthClampRangeEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetDepthClampRangeEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetDepthClampRangeEXT");
            return;
        }
        resolved(commandBuffer, depthClampMode, pDepthClampRange);
    }
    void on_vkCmdSetDepthClipEnableEXT(VkCommandBuffer commandBuffer, VkBool32 depthClipEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetDepthClipEnableEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetDepthClipEnableEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetDepthClipEnableEXT");
            return;
        }
        resolved(commandBuffer, depthClipEnable);
    }
    void on_vkCmdSetDepthClipNegativeOneToOneEXT(VkCommandBuffer commandBuffer, VkBool32 negativeOneToOne) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetDepthClipNegativeOneToOneEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetDepthClipNegativeOneToOneEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetDepthClipNegativeOneToOneEXT");
            return;
        }
        resolved(commandBuffer, negativeOneToOne);
    }
    void on_vkCmdSetDepthCompareOpEXT(VkCommandBuffer commandBuffer, VkCompareOp depthCompareOp) override {
        ::vkCmdSetDepthCompareOp(commandBuffer, depthCompareOp);
    }
    void on_vkCmdSetDepthTestEnableEXT(VkCommandBuffer commandBuffer, VkBool32 depthTestEnable) override {
        ::vkCmdSetDepthTestEnable(commandBuffer, depthTestEnable);
    }
    void on_vkCmdSetDepthWriteEnableEXT(VkCommandBuffer commandBuffer, VkBool32 depthWriteEnable) override {
        ::vkCmdSetDepthWriteEnable(commandBuffer, depthWriteEnable);
    }
    void on_vkCmdSetDescriptorBufferOffsetsEXT(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout, uint32_t firstSet, uint32_t setCount, const uint32_t* pBufferIndices, const VkDeviceSize* pOffsets) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetDescriptorBufferOffsetsEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetDescriptorBufferOffsetsEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetDescriptorBufferOffsetsEXT");
            return;
        }
        resolved(commandBuffer, pipelineBindPoint, layout, firstSet, setCount, pBufferIndices, pOffsets);
    }
    void on_vkCmdSetExtraPrimitiveOverestimationSizeEXT(VkCommandBuffer commandBuffer, float extraPrimitiveOverestimationSize) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetExtraPrimitiveOverestimationSizeEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetExtraPrimitiveOverestimationSizeEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetExtraPrimitiveOverestimationSizeEXT");
            return;
        }
        resolved(commandBuffer, extraPrimitiveOverestimationSize);
    }
    void on_vkCmdSetFragmentShadingRateKHR(VkCommandBuffer commandBuffer, const VkExtent2D* pFragmentSize, const VkFragmentShadingRateCombinerOpKHR* combinerOps) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetFragmentShadingRateKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetFragmentShadingRateKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdSetFragmentShadingRateKHR");
            return;
        }
        resolved(commandBuffer, pFragmentSize, combinerOps);
    }
    void on_vkCmdSetFrontFaceEXT(VkCommandBuffer commandBuffer, VkFrontFace frontFace) override {
        ::vkCmdSetFrontFace(commandBuffer, frontFace);
    }
    void on_vkCmdSetLineRasterizationModeEXT(VkCommandBuffer commandBuffer, VkLineRasterizationModeEXT lineRasterizationMode) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetLineRasterizationModeEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetLineRasterizationModeEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetLineRasterizationModeEXT");
            return;
        }
        resolved(commandBuffer, lineRasterizationMode);
    }
    void on_vkCmdSetLineStippleEXT(VkCommandBuffer commandBuffer, uint32_t lineStippleFactor, uint16_t lineStipplePattern) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetLineStippleEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetLineStippleEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetLineStippleEXT");
            return;
        }
        resolved(commandBuffer, lineStippleFactor, lineStipplePattern);
    }
    void on_vkCmdSetLineStippleEnableEXT(VkCommandBuffer commandBuffer, VkBool32 stippledLineEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetLineStippleEnableEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetLineStippleEnableEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetLineStippleEnableEXT");
            return;
        }
        resolved(commandBuffer, stippledLineEnable);
    }
    void on_vkCmdSetLogicOpEnableEXT(VkCommandBuffer commandBuffer, VkBool32 logicOpEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetLogicOpEnableEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetLogicOpEnableEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetLogicOpEnableEXT");
            return;
        }
        resolved(commandBuffer, logicOpEnable);
    }
    void on_vkCmdSetPolygonModeEXT(VkCommandBuffer commandBuffer, VkPolygonMode polygonMode) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetPolygonModeEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetPolygonModeEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetPolygonModeEXT");
            return;
        }
        resolved(commandBuffer, polygonMode);
    }
    void on_vkCmdSetPrimitiveTopologyEXT(VkCommandBuffer commandBuffer, VkPrimitiveTopology primitiveTopology) override {
        ::vkCmdSetPrimitiveTopology(commandBuffer, primitiveTopology);
    }
    void on_vkCmdSetProvokingVertexModeEXT(VkCommandBuffer commandBuffer, VkProvokingVertexModeEXT provokingVertexMode) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetProvokingVertexModeEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetProvokingVertexModeEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetProvokingVertexModeEXT");
            return;
        }
        resolved(commandBuffer, provokingVertexMode);
    }
    void on_vkCmdSetRasterizationSamplesEXT(VkCommandBuffer commandBuffer, VkSampleCountFlagBits rasterizationSamples) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetRasterizationSamplesEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetRasterizationSamplesEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetRasterizationSamplesEXT");
            return;
        }
        resolved(commandBuffer, rasterizationSamples);
    }
    void on_vkCmdSetRasterizationStreamEXT(VkCommandBuffer commandBuffer, uint32_t rasterizationStream) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetRasterizationStreamEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetRasterizationStreamEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetRasterizationStreamEXT");
            return;
        }
        resolved(commandBuffer, rasterizationStream);
    }
    void on_vkCmdSetRayTracingPipelineStackSizeKHR(VkCommandBuffer commandBuffer, uint32_t pipelineStackSize) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetRayTracingPipelineStackSizeKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetRayTracingPipelineStackSizeKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdSetRayTracingPipelineStackSizeKHR");
            return;
        }
        resolved(commandBuffer, pipelineStackSize);
    }
    void on_vkCmdSetRepresentativeFragmentTestEnableNV(VkCommandBuffer commandBuffer, VkBool32 representativeFragmentTestEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetRepresentativeFragmentTestEnableNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetRepresentativeFragmentTestEnableNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetRepresentativeFragmentTestEnableNV");
            return;
        }
        resolved(commandBuffer, representativeFragmentTestEnable);
    }
    void on_vkCmdSetSampleLocationsEnableEXT(VkCommandBuffer commandBuffer, VkBool32 sampleLocationsEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetSampleLocationsEnableEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetSampleLocationsEnableEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetSampleLocationsEnableEXT");
            return;
        }
        resolved(commandBuffer, sampleLocationsEnable);
    }
    void on_vkCmdSetSampleMaskEXT(VkCommandBuffer commandBuffer, VkSampleCountFlagBits samples, const VkSampleMask* pSampleMask) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetSampleMaskEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetSampleMaskEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetSampleMaskEXT");
            return;
        }
        resolved(commandBuffer, samples, pSampleMask);
    }
    void on_vkCmdSetScissorWithCountEXT(VkCommandBuffer commandBuffer, uint32_t scissorCount, const VkRect2D* pScissors) override {
        ::vkCmdSetScissorWithCount(commandBuffer, scissorCount, pScissors);
    }
    void on_vkCmdSetShadingRateImageEnableNV(VkCommandBuffer commandBuffer, VkBool32 shadingRateImageEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetShadingRateImageEnableNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetShadingRateImageEnableNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetShadingRateImageEnableNV");
            return;
        }
        resolved(commandBuffer, shadingRateImageEnable);
    }
    void on_vkCmdSetStencilOpEXT(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp) override {
        ::vkCmdSetStencilOp(commandBuffer, faceMask, failOp, passOp, depthFailOp, compareOp);
    }
    void on_vkCmdSetStencilTestEnableEXT(VkCommandBuffer commandBuffer, VkBool32 stencilTestEnable) override {
        ::vkCmdSetStencilTestEnable(commandBuffer, stencilTestEnable);
    }
    void on_vkCmdSetTessellationDomainOriginEXT(VkCommandBuffer commandBuffer, VkTessellationDomainOrigin domainOrigin) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetTessellationDomainOriginEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetTessellationDomainOriginEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetTessellationDomainOriginEXT");
            return;
        }
        resolved(commandBuffer, domainOrigin);
    }
    void on_vkCmdSetViewportSwizzleNV(VkCommandBuffer commandBuffer, uint32_t firstViewport, uint32_t viewportCount, const VkViewportSwizzleNV* pViewportSwizzles) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetViewportSwizzleNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetViewportSwizzleNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetViewportSwizzleNV");
            return;
        }
        resolved(commandBuffer, firstViewport, viewportCount, pViewportSwizzles);
    }
    void on_vkCmdSetViewportWScalingEnableNV(VkCommandBuffer commandBuffer, VkBool32 viewportWScalingEnable) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetViewportWScalingEnableNV>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetViewportWScalingEnableNV));
        if (resolved == nullptr) {
            unresolved("vkCmdSetViewportWScalingEnableNV");
            return;
        }
        resolved(commandBuffer, viewportWScalingEnable);
    }
    void on_vkCmdSetViewportWithCountEXT(VkCommandBuffer commandBuffer, uint32_t viewportCount, const VkViewport* pViewports) override {
        ::vkCmdSetViewportWithCount(commandBuffer, viewportCount, pViewports);
    }
    void on_vkCmdTraceRaysIndirectKHR(VkCommandBuffer commandBuffer, const VkStridedDeviceAddressRegionKHR* pRaygenShaderBindingTable, const VkStridedDeviceAddressRegionKHR* pMissShaderBindingTable, const VkStridedDeviceAddressRegionKHR* pHitShaderBindingTable, const VkStridedDeviceAddressRegionKHR* pCallableShaderBindingTable, VkDeviceAddress indirectDeviceAddress) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdTraceRaysIndirectKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdTraceRaysIndirectKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdTraceRaysIndirectKHR");
            return;
        }
        resolved(commandBuffer, pRaygenShaderBindingTable, pMissShaderBindingTable, pHitShaderBindingTable, pCallableShaderBindingTable, indirectDeviceAddress);
    }
    void on_vkCmdTraceRaysKHR(VkCommandBuffer commandBuffer, const VkStridedDeviceAddressRegionKHR* pRaygenShaderBindingTable, const VkStridedDeviceAddressRegionKHR* pMissShaderBindingTable, const VkStridedDeviceAddressRegionKHR* pHitShaderBindingTable, const VkStridedDeviceAddressRegionKHR* pCallableShaderBindingTable, uint32_t width, uint32_t height, uint32_t depth) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdTraceRaysKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdTraceRaysKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdTraceRaysKHR");
            return;
        }
        resolved(commandBuffer, pRaygenShaderBindingTable, pMissShaderBindingTable, pHitShaderBindingTable, pCallableShaderBindingTable, width, height, depth);
    }
    void on_vkCmdWriteAccelerationStructuresPropertiesKHR(VkCommandBuffer commandBuffer, uint32_t accelerationStructureCount, const VkAccelerationStructureKHR* pAccelerationStructures, VkQueryType queryType, VkQueryPool queryPool, uint32_t firstQuery) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdWriteAccelerationStructuresPropertiesKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdWriteAccelerationStructuresPropertiesKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdWriteAccelerationStructuresPropertiesKHR");
            return;
        }
        resolved(commandBuffer, accelerationStructureCount, pAccelerationStructures, queryType, queryPool, firstQuery);
    }
    VkResult on_vkCopyAccelerationStructureKHR(VkDevice device, VkDeferredOperationKHR deferredOperation, const VkCopyAccelerationStructureInfoKHR* pInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCopyAccelerationStructureKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCopyAccelerationStructureKHR));
        if (resolved == nullptr) {
            unresolved("vkCopyAccelerationStructureKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, deferredOperation, pInfo);
    }
    VkResult on_vkCopyAccelerationStructureToMemoryKHR(VkDevice device, VkDeferredOperationKHR deferredOperation, const VkCopyAccelerationStructureToMemoryInfoKHR* pInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCopyAccelerationStructureToMemoryKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCopyAccelerationStructureToMemoryKHR));
        if (resolved == nullptr) {
            unresolved("vkCopyAccelerationStructureToMemoryKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, deferredOperation, pInfo);
    }
    VkResult on_vkCopyImageToImageEXT(VkDevice device, const VkCopyImageToImageInfo* pCopyImageToImageInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCopyImageToImageEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCopyImageToImageEXT));
        if (resolved == nullptr) {
            unresolved("vkCopyImageToImageEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pCopyImageToImageInfo);
    }
    VkResult on_vkCopyImageToMemoryEXT(VkDevice device, const VkCopyImageToMemoryInfo* pCopyImageToMemoryInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCopyImageToMemoryEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCopyImageToMemoryEXT));
        if (resolved == nullptr) {
            unresolved("vkCopyImageToMemoryEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pCopyImageToMemoryInfo);
    }
    VkResult on_vkCopyMemoryToAccelerationStructureKHR(VkDevice device, VkDeferredOperationKHR deferredOperation, const VkCopyMemoryToAccelerationStructureInfoKHR* pInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCopyMemoryToAccelerationStructureKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCopyMemoryToAccelerationStructureKHR));
        if (resolved == nullptr) {
            unresolved("vkCopyMemoryToAccelerationStructureKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, deferredOperation, pInfo);
    }
    VkResult on_vkCopyMemoryToImageEXT(VkDevice device, const VkCopyMemoryToImageInfo* pCopyMemoryToImageInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCopyMemoryToImageEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCopyMemoryToImageEXT));
        if (resolved == nullptr) {
            unresolved("vkCopyMemoryToImageEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pCopyMemoryToImageInfo);
    }
    VkResult on_vkCreateAccelerationStructureKHR(VkDevice device, const VkAccelerationStructureCreateInfoKHR* pCreateInfo, const VkAllocationCallbacks*, VkAccelerationStructureKHR* pAccelerationStructure) override {
        const auto resolved = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCreateAccelerationStructureKHR));
        if (resolved == nullptr) {
            unresolved("vkCreateAccelerationStructureKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pCreateInfo, nullptr, pAccelerationStructure);
    }
    VkResult on_vkCreateDeferredOperationKHR(VkDevice device, const VkAllocationCallbacks*, VkDeferredOperationKHR* pDeferredOperation) override {
        const auto resolved = reinterpret_cast<PFN_vkCreateDeferredOperationKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCreateDeferredOperationKHR));
        if (resolved == nullptr) {
            unresolved("vkCreateDeferredOperationKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, nullptr, pDeferredOperation);
    }
    VkResult on_vkCreateRayTracingPipelinesKHR(VkDevice device, VkDeferredOperationKHR deferredOperation, VkPipelineCache pipelineCache, uint32_t createInfoCount, const VkRayTracingPipelineCreateInfoKHR* pCreateInfos, const VkAllocationCallbacks*, VkPipeline* pPipelines) override {
        const auto resolved = reinterpret_cast<PFN_vkCreateRayTracingPipelinesKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCreateRayTracingPipelinesKHR));
        if (resolved == nullptr) {
            unresolved("vkCreateRayTracingPipelinesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, deferredOperation, pipelineCache, createInfoCount, pCreateInfos, nullptr, pPipelines);
    }
    VkResult on_vkCreateShadersEXT(VkDevice device, uint32_t createInfoCount, const VkShaderCreateInfoEXT* pCreateInfos, const VkAllocationCallbacks*, VkShaderEXT* pShaders) override {
        const auto resolved = reinterpret_cast<PFN_vkCreateShadersEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCreateShadersEXT));
        if (resolved == nullptr) {
            unresolved("vkCreateShadersEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, createInfoCount, pCreateInfos, nullptr, pShaders);
    }
    VkResult on_vkDeferredOperationJoinKHR(VkDevice device, VkDeferredOperationKHR operation) override {
        const auto resolved = reinterpret_cast<PFN_vkDeferredOperationJoinKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkDeferredOperationJoinKHR));
        if (resolved == nullptr) {
            unresolved("vkDeferredOperationJoinKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, operation);
    }
    void on_vkDestroyAccelerationStructureKHR(VkDevice device, VkAccelerationStructureKHR accelerationStructure, const VkAllocationCallbacks*) override {
        const auto resolved = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkDestroyAccelerationStructureKHR));
        if (resolved == nullptr) {
            unresolved("vkDestroyAccelerationStructureKHR");
            return;
        }
        resolved(device, accelerationStructure, nullptr);
    }
    void on_vkDestroyDeferredOperationKHR(VkDevice device, VkDeferredOperationKHR operation, const VkAllocationCallbacks*) override {
        const auto resolved = reinterpret_cast<PFN_vkDestroyDeferredOperationKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkDestroyDeferredOperationKHR));
        if (resolved == nullptr) {
            unresolved("vkDestroyDeferredOperationKHR");
            return;
        }
        resolved(device, operation, nullptr);
    }
    void on_vkDestroyShaderEXT(VkDevice device, VkShaderEXT shader, const VkAllocationCallbacks*) override {
        const auto resolved = reinterpret_cast<PFN_vkDestroyShaderEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkDestroyShaderEXT));
        if (resolved == nullptr) {
            unresolved("vkDestroyShaderEXT");
            return;
        }
        resolved(device, shader, nullptr);
    }
    void on_vkGetAccelerationStructureBuildSizesKHR(VkDevice device, VkAccelerationStructureBuildTypeKHR buildType, const VkAccelerationStructureBuildGeometryInfoKHR* pBuildInfo, const uint32_t* pMaxPrimitiveCounts, VkAccelerationStructureBuildSizesInfoKHR* pSizeInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetAccelerationStructureBuildSizesKHR));
        if (resolved == nullptr) {
            unresolved("vkGetAccelerationStructureBuildSizesKHR");
            return;
        }
        resolved(device, buildType, pBuildInfo, pMaxPrimitiveCounts, pSizeInfo);
    }
    VkDeviceAddress on_vkGetAccelerationStructureDeviceAddressKHR(VkDevice device, const VkAccelerationStructureDeviceAddressInfoKHR* pInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetAccelerationStructureDeviceAddressKHR));
        if (resolved == nullptr) {
            unresolved("vkGetAccelerationStructureDeviceAddressKHR");
            return VkDeviceAddress{};
        }
        return resolved(device, pInfo);
    }
    uint32_t on_vkGetDeferredOperationMaxConcurrencyKHR(VkDevice device, VkDeferredOperationKHR operation) override {
        const auto resolved = reinterpret_cast<PFN_vkGetDeferredOperationMaxConcurrencyKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDeferredOperationMaxConcurrencyKHR));
        if (resolved == nullptr) {
            unresolved("vkGetDeferredOperationMaxConcurrencyKHR");
            return uint32_t{};
        }
        return resolved(device, operation);
    }
    VkResult on_vkGetDeferredOperationResultKHR(VkDevice device, VkDeferredOperationKHR operation) override {
        const auto resolved = reinterpret_cast<PFN_vkGetDeferredOperationResultKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDeferredOperationResultKHR));
        if (resolved == nullptr) {
            unresolved("vkGetDeferredOperationResultKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, operation);
    }
    void on_vkGetDescriptorEXT(VkDevice device, const VkDescriptorGetInfoEXT* pDescriptorInfo, size_t dataSize, void* pDescriptor) override {
        const auto resolved = reinterpret_cast<PFN_vkGetDescriptorEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDescriptorEXT));
        if (resolved == nullptr) {
            unresolved("vkGetDescriptorEXT");
            return;
        }
        resolved(device, pDescriptorInfo, dataSize, pDescriptor);
    }
    void on_vkGetDescriptorSetLayoutBindingOffsetEXT(VkDevice device, VkDescriptorSetLayout layout, uint32_t binding, VkDeviceSize* pOffset) override {
        const auto resolved = reinterpret_cast<PFN_vkGetDescriptorSetLayoutBindingOffsetEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDescriptorSetLayoutBindingOffsetEXT));
        if (resolved == nullptr) {
            unresolved("vkGetDescriptorSetLayoutBindingOffsetEXT");
            return;
        }
        resolved(device, layout, binding, pOffset);
    }
    void on_vkGetDescriptorSetLayoutSizeEXT(VkDevice device, VkDescriptorSetLayout layout, VkDeviceSize* pLayoutSizeInBytes) override {
        const auto resolved = reinterpret_cast<PFN_vkGetDescriptorSetLayoutSizeEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDescriptorSetLayoutSizeEXT));
        if (resolved == nullptr) {
            unresolved("vkGetDescriptorSetLayoutSizeEXT");
            return;
        }
        resolved(device, layout, pLayoutSizeInBytes);
    }
    void on_vkGetDeviceAccelerationStructureCompatibilityKHR(VkDevice device, const VkAccelerationStructureVersionInfoKHR* pVersionInfo, VkAccelerationStructureCompatibilityKHR* pCompatibility) override {
        const auto resolved = reinterpret_cast<PFN_vkGetDeviceAccelerationStructureCompatibilityKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDeviceAccelerationStructureCompatibilityKHR));
        if (resolved == nullptr) {
            unresolved("vkGetDeviceAccelerationStructureCompatibilityKHR");
            return;
        }
        resolved(device, pVersionInfo, pCompatibility);
    }
    void on_vkGetImageSubresourceLayout2EXT(VkDevice device, VkImage image, const VkImageSubresource2* pSubresource, VkSubresourceLayout2* pLayout) override {
        const auto resolved = reinterpret_cast<PFN_vkGetImageSubresourceLayout2EXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetImageSubresourceLayout2EXT));
        if (resolved == nullptr) {
            unresolved("vkGetImageSubresourceLayout2EXT");
            return;
        }
        resolved(device, image, pSubresource, pLayout);
    }
    VkResult on_vkGetPhysicalDeviceFragmentShadingRatesKHR(VkPhysicalDevice physicalDevice, uint32_t* pFragmentShadingRateCount, VkPhysicalDeviceFragmentShadingRateKHR* pFragmentShadingRates) override {
        const auto resolved = reinterpret_cast<PFN_vkGetPhysicalDeviceFragmentShadingRatesKHR>(instance_entry(reinterpret_cast<uint64_t>(physicalDevice), "vkGetPhysicalDeviceFragmentShadingRatesKHR"));
        if (resolved == nullptr) {
            unresolved("vkGetPhysicalDeviceFragmentShadingRatesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(physicalDevice, pFragmentShadingRateCount, pFragmentShadingRates);
    }
    VkResult on_vkGetRayTracingCaptureReplayShaderGroupHandlesKHR(VkDevice device, VkPipeline pipeline, uint32_t firstGroup, uint32_t groupCount, size_t dataSize, void* pData) override {
        const auto resolved = reinterpret_cast<PFN_vkGetRayTracingCaptureReplayShaderGroupHandlesKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetRayTracingCaptureReplayShaderGroupHandlesKHR));
        if (resolved == nullptr) {
            unresolved("vkGetRayTracingCaptureReplayShaderGroupHandlesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pipeline, firstGroup, groupCount, dataSize, pData);
    }
    VkResult on_vkGetRayTracingShaderGroupHandlesKHR(VkDevice device, VkPipeline pipeline, uint32_t firstGroup, uint32_t groupCount, size_t dataSize, void* pData) override {
        const auto resolved = reinterpret_cast<PFN_vkGetRayTracingShaderGroupHandlesKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetRayTracingShaderGroupHandlesKHR));
        if (resolved == nullptr) {
            unresolved("vkGetRayTracingShaderGroupHandlesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pipeline, firstGroup, groupCount, dataSize, pData);
    }
    VkDeviceSize on_vkGetRayTracingShaderGroupStackSizeKHR(VkDevice device, VkPipeline pipeline, uint32_t group, VkShaderGroupShaderKHR groupShader) override {
        const auto resolved = reinterpret_cast<PFN_vkGetRayTracingShaderGroupStackSizeKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetRayTracingShaderGroupStackSizeKHR));
        if (resolved == nullptr) {
            unresolved("vkGetRayTracingShaderGroupStackSizeKHR");
            return VkDeviceSize{};
        }
        return resolved(device, pipeline, group, groupShader);
    }
    VkResult on_vkGetShaderBinaryDataEXT(VkDevice device, VkShaderEXT shader, size_t* pDataSize, void* pData) override {
        const auto resolved = reinterpret_cast<PFN_vkGetShaderBinaryDataEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetShaderBinaryDataEXT));
        if (resolved == nullptr) {
            unresolved("vkGetShaderBinaryDataEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, shader, pDataSize, pData);
    }
    VkResult on_vkTransitionImageLayoutEXT(VkDevice device, uint32_t transitionCount, const VkHostImageLayoutTransitionInfo* pTransitions) override {
        const auto resolved = reinterpret_cast<PFN_vkTransitionImageLayoutEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkTransitionImageLayoutEXT));
        if (resolved == nullptr) {
            unresolved("vkTransitionImageLayoutEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, transitionCount, pTransitions);
    }
    VkResult on_vkWriteAccelerationStructuresPropertiesKHR(VkDevice device, uint32_t accelerationStructureCount, const VkAccelerationStructureKHR* pAccelerationStructures, VkQueryType queryType, size_t dataSize, void* pData, size_t stride) override {
        const auto resolved = reinterpret_cast<PFN_vkWriteAccelerationStructuresPropertiesKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkWriteAccelerationStructuresPropertiesKHR));
        if (resolved == nullptr) {
            unresolved("vkWriteAccelerationStructuresPropertiesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, accelerationStructureCount, pAccelerationStructures, queryType, dataSize, pData, stride);
    }
    VkResult on_vkGetCalibratedTimestampsEXT(VkDevice device, uint32_t timestampCount, const VkCalibratedTimestampInfoKHR* pTimestampInfos, uint64_t* pTimestamps, uint64_t* pMaxDeviation) override {
        const auto resolved = reinterpret_cast<PFN_vkGetCalibratedTimestampsEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetCalibratedTimestampsEXT));
        if (resolved == nullptr) {
            unresolved("vkGetCalibratedTimestampsEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, timestampCount, pTimestampInfos, pTimestamps, pMaxDeviation);
    }
    VkResult on_vkGetPhysicalDeviceCalibrateableTimeDomainsEXT(VkPhysicalDevice physicalDevice, uint32_t* pTimeDomainCount, VkTimeDomainKHR* pTimeDomains) override {
        const auto resolved = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsEXT>(instance_entry(reinterpret_cast<uint64_t>(physicalDevice), "vkGetPhysicalDeviceCalibrateableTimeDomainsEXT"));
        if (resolved == nullptr) {
            unresolved("vkGetPhysicalDeviceCalibrateableTimeDomainsEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(physicalDevice, pTimeDomainCount, pTimeDomains);
    }
    void on_vkCmdSetRenderingAttachmentLocationsKHR(VkCommandBuffer commandBuffer, const VkRenderingAttachmentLocationInfo* pLocationInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetRenderingAttachmentLocationsKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetRenderingAttachmentLocationsKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdSetRenderingAttachmentLocationsKHR");
            return;
        }
        resolved(commandBuffer, pLocationInfo);
    }
    void on_vkCmdSetRenderingInputAttachmentIndicesKHR(VkCommandBuffer commandBuffer, const VkRenderingInputAttachmentIndexInfo* pInputAttachmentIndexInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetRenderingInputAttachmentIndicesKHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetRenderingInputAttachmentIndicesKHR));
        if (resolved == nullptr) {
            unresolved("vkCmdSetRenderingInputAttachmentIndicesKHR");
            return;
        }
        resolved(commandBuffer, pInputAttachmentIndexInfo);
    }
    void on_vkCmdBindIndexBuffer2KHR(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size, VkIndexType indexType) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBindIndexBuffer2KHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBindIndexBuffer2KHR));
        if (resolved == nullptr) {
            unresolved("vkCmdBindIndexBuffer2KHR");
            return;
        }
        resolved(commandBuffer, buffer, offset, size, indexType);
    }
    VkResult on_vkCreatePipelineBinariesKHR(VkDevice device, const VkPipelineBinaryCreateInfoKHR* pCreateInfo, const VkAllocationCallbacks*, VkPipelineBinaryHandlesInfoKHR* pBinaries) override {
        const auto resolved = reinterpret_cast<PFN_vkCreatePipelineBinariesKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCreatePipelineBinariesKHR));
        if (resolved == nullptr) {
            unresolved("vkCreatePipelineBinariesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pCreateInfo, nullptr, pBinaries);
    }
    void on_vkDestroyPipelineBinaryKHR(VkDevice device, VkPipelineBinaryKHR pipelineBinary, const VkAllocationCallbacks*) override {
        const auto resolved = reinterpret_cast<PFN_vkDestroyPipelineBinaryKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkDestroyPipelineBinaryKHR));
        if (resolved == nullptr) {
            unresolved("vkDestroyPipelineBinaryKHR");
            return;
        }
        resolved(device, pipelineBinary, nullptr);
    }
    void on_vkGetDeviceImageSubresourceLayoutKHR(VkDevice device, const VkDeviceImageSubresourceInfo* pInfo, VkSubresourceLayout2* pLayout) override {
        const auto resolved = reinterpret_cast<PFN_vkGetDeviceImageSubresourceLayoutKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDeviceImageSubresourceLayoutKHR));
        if (resolved == nullptr) {
            unresolved("vkGetDeviceImageSubresourceLayoutKHR");
            return;
        }
        resolved(device, pInfo, pLayout);
    }
    void on_vkGetImageSubresourceLayout2KHR(VkDevice device, VkImage image, const VkImageSubresource2* pSubresource, VkSubresourceLayout2* pLayout) override {
        const auto resolved = reinterpret_cast<PFN_vkGetImageSubresourceLayout2KHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetImageSubresourceLayout2KHR));
        if (resolved == nullptr) {
            unresolved("vkGetImageSubresourceLayout2KHR");
            return;
        }
        resolved(device, image, pSubresource, pLayout);
    }
    VkResult on_vkGetPipelineBinaryDataKHR(VkDevice device, const VkPipelineBinaryDataInfoKHR* pInfo, VkPipelineBinaryKeyKHR* pPipelineBinaryKey, size_t* pPipelineBinaryDataSize, void* pPipelineBinaryData) override {
        const auto resolved = reinterpret_cast<PFN_vkGetPipelineBinaryDataKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetPipelineBinaryDataKHR));
        if (resolved == nullptr) {
            unresolved("vkGetPipelineBinaryDataKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pInfo, pPipelineBinaryKey, pPipelineBinaryDataSize, pPipelineBinaryData);
    }
    VkResult on_vkGetPipelineKeyKHR(VkDevice device, const VkPipelineCreateInfoKHR* pPipelineCreateInfo, VkPipelineBinaryKeyKHR* pPipelineKey) override {
        const auto resolved = reinterpret_cast<PFN_vkGetPipelineKeyKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetPipelineKeyKHR));
        if (resolved == nullptr) {
            unresolved("vkGetPipelineKeyKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pPipelineCreateInfo, pPipelineKey);
    }
    void on_vkGetRenderingAreaGranularityKHR(VkDevice device, const VkRenderingAreaInfo* pRenderingAreaInfo, VkExtent2D* pGranularity) override {
        const auto resolved = reinterpret_cast<PFN_vkGetRenderingAreaGranularityKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetRenderingAreaGranularityKHR));
        if (resolved == nullptr) {
            unresolved("vkGetRenderingAreaGranularityKHR");
            return;
        }
        resolved(device, pRenderingAreaInfo, pGranularity);
    }
    VkResult on_vkReleaseCapturedPipelineDataKHR(VkDevice device, const VkReleaseCapturedPipelineDataInfoKHR* pInfo, const VkAllocationCallbacks*) override {
        const auto resolved = reinterpret_cast<PFN_vkReleaseCapturedPipelineDataKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkReleaseCapturedPipelineDataKHR));
        if (resolved == nullptr) {
            unresolved("vkReleaseCapturedPipelineDataKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pInfo, nullptr);
    }
    void on_vkCmdBeginQueryIndexedEXT(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query, VkQueryControlFlags flags, uint32_t index) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBeginQueryIndexedEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBeginQueryIndexedEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdBeginQueryIndexedEXT");
            return;
        }
        resolved(commandBuffer, queryPool, query, flags, index);
    }
    void on_vkCmdBeginTransformFeedbackEXT(VkCommandBuffer commandBuffer, uint32_t firstCounterBuffer, uint32_t counterBufferCount, const VkBuffer* pCounterBuffers, const VkDeviceSize* pCounterBufferOffsets) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBeginTransformFeedbackEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBeginTransformFeedbackEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdBeginTransformFeedbackEXT");
            return;
        }
        resolved(commandBuffer, firstCounterBuffer, counterBufferCount, pCounterBuffers, pCounterBufferOffsets);
    }
    void on_vkCmdBindTransformFeedbackBuffersEXT(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount, const VkBuffer* pBuffers, const VkDeviceSize* pOffsets, const VkDeviceSize* pSizes) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBindTransformFeedbackBuffersEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBindTransformFeedbackBuffersEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdBindTransformFeedbackBuffersEXT");
            return;
        }
        resolved(commandBuffer, firstBinding, bindingCount, pBuffers, pOffsets, pSizes);
    }
    void on_vkCmdDrawIndirectByteCountEXT(VkCommandBuffer commandBuffer, uint32_t instanceCount, uint32_t firstInstance, VkBuffer counterBuffer, VkDeviceSize counterBufferOffset, uint32_t counterOffset, uint32_t vertexStride) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdDrawIndirectByteCountEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdDrawIndirectByteCountEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdDrawIndirectByteCountEXT");
            return;
        }
        resolved(commandBuffer, instanceCount, firstInstance, counterBuffer, counterBufferOffset, counterOffset, vertexStride);
    }
    void on_vkCmdEndQueryIndexedEXT(VkCommandBuffer commandBuffer, VkQueryPool queryPool, uint32_t query, uint32_t index) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdEndQueryIndexedEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdEndQueryIndexedEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdEndQueryIndexedEXT");
            return;
        }
        resolved(commandBuffer, queryPool, query, index);
    }
    void on_vkCmdEndTransformFeedbackEXT(VkCommandBuffer commandBuffer, uint32_t firstCounterBuffer, uint32_t counterBufferCount, const VkBuffer* pCounterBuffers, const VkDeviceSize* pCounterBufferOffsets) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdEndTransformFeedbackEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdEndTransformFeedbackEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdEndTransformFeedbackEXT");
            return;
        }
        resolved(commandBuffer, firstCounterBuffer, counterBufferCount, pCounterBuffers, pCounterBufferOffsets);
    }
    void on_vkSetDeviceMemoryPriorityEXT(VkDevice device, VkDeviceMemory memory, float priority) override {
        const auto resolved = reinterpret_cast<PFN_vkSetDeviceMemoryPriorityEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkSetDeviceMemoryPriorityEXT));
        if (resolved == nullptr) {
            unresolved("vkSetDeviceMemoryPriorityEXT");
            return;
        }
        resolved(device, memory, priority);
    }
    VkResult on_vkGetFenceFdKHR(VkDevice device, const VkFenceGetFdInfoKHR* pGetFdInfo, int* pFd) override {
        const auto resolved = reinterpret_cast<PFN_vkGetFenceFdKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetFenceFdKHR));
        if (resolved == nullptr) {
            unresolved("vkGetFenceFdKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pGetFdInfo, pFd);
    }
    VkResult on_vkGetMemoryFdKHR(VkDevice device, const VkMemoryGetFdInfoKHR* pGetFdInfo, int* pFd) override {
        const auto resolved = reinterpret_cast<PFN_vkGetMemoryFdKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetMemoryFdKHR));
        if (resolved == nullptr) {
            unresolved("vkGetMemoryFdKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pGetFdInfo, pFd);
    }
    VkResult on_vkGetMemoryFdPropertiesKHR(VkDevice device, VkExternalMemoryHandleTypeFlagBits handleType, int fd, VkMemoryFdPropertiesKHR* pMemoryFdProperties) override {
        const auto resolved = reinterpret_cast<PFN_vkGetMemoryFdPropertiesKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetMemoryFdPropertiesKHR));
        if (resolved == nullptr) {
            unresolved("vkGetMemoryFdPropertiesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, handleType, fd, pMemoryFdProperties);
    }
    VkResult on_vkGetSemaphoreFdKHR(VkDevice device, const VkSemaphoreGetFdInfoKHR* pGetFdInfo, int* pFd) override {
        const auto resolved = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetSemaphoreFdKHR));
        if (resolved == nullptr) {
            unresolved("vkGetSemaphoreFdKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pGetFdInfo, pFd);
    }
    VkResult on_vkImportFenceFdKHR(VkDevice device, const VkImportFenceFdInfoKHR* pImportFenceFdInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkImportFenceFdKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkImportFenceFdKHR));
        if (resolved == nullptr) {
            unresolved("vkImportFenceFdKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pImportFenceFdInfo);
    }
    VkResult on_vkImportSemaphoreFdKHR(VkDevice device, const VkImportSemaphoreFdInfoKHR* pImportSemaphoreFdInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkImportSemaphoreFdKHR));
        if (resolved == nullptr) {
            unresolved("vkImportSemaphoreFdKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pImportSemaphoreFdInfo);
    }
    void on_vkAntiLagUpdateAMD(VkDevice device, const VkAntiLagDataAMD* pData) override {
        const auto resolved = reinterpret_cast<PFN_vkAntiLagUpdateAMD>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkAntiLagUpdateAMD));
        if (resolved == nullptr) {
            unresolved("vkAntiLagUpdateAMD");
            return;
        }
        resolved(device, pData);
    }
    void on_vkCmdBindDescriptorBufferEmbeddedSamplers2EXT(VkCommandBuffer commandBuffer, const VkBindDescriptorBufferEmbeddedSamplersInfoEXT* pBindDescriptorBufferEmbeddedSamplersInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBindDescriptorBufferEmbeddedSamplers2EXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBindDescriptorBufferEmbeddedSamplers2EXT));
        if (resolved == nullptr) {
            unresolved("vkCmdBindDescriptorBufferEmbeddedSamplers2EXT");
            return;
        }
        resolved(commandBuffer, pBindDescriptorBufferEmbeddedSamplersInfo);
    }
    void on_vkCmdBindDescriptorSets2KHR(VkCommandBuffer commandBuffer, const VkBindDescriptorSetsInfo* pBindDescriptorSetsInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdBindDescriptorSets2KHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdBindDescriptorSets2KHR));
        if (resolved == nullptr) {
            unresolved("vkCmdBindDescriptorSets2KHR");
            return;
        }
        resolved(commandBuffer, pBindDescriptorSetsInfo);
    }
    void on_vkCmdDrawMultiEXT(VkCommandBuffer commandBuffer, uint32_t drawCount, const VkMultiDrawInfoEXT* pVertexInfo, uint32_t instanceCount, uint32_t firstInstance, uint32_t stride) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdDrawMultiEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdDrawMultiEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdDrawMultiEXT");
            return;
        }
        resolved(commandBuffer, drawCount, pVertexInfo, instanceCount, firstInstance, stride);
    }
    void on_vkCmdDrawMultiIndexedEXT(VkCommandBuffer commandBuffer, uint32_t drawCount, const VkMultiDrawIndexedInfoEXT* pIndexInfo, uint32_t instanceCount, uint32_t firstInstance, uint32_t stride, const int32_t* pVertexOffset) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdDrawMultiIndexedEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdDrawMultiIndexedEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdDrawMultiIndexedEXT");
            return;
        }
        resolved(commandBuffer, drawCount, pIndexInfo, instanceCount, firstInstance, stride, pVertexOffset);
    }
    void on_vkCmdPushConstants2KHR(VkCommandBuffer commandBuffer, const VkPushConstantsInfo* pPushConstantsInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdPushConstants2KHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdPushConstants2KHR));
        if (resolved == nullptr) {
            unresolved("vkCmdPushConstants2KHR");
            return;
        }
        resolved(commandBuffer, pPushConstantsInfo);
    }
    void on_vkCmdPushDescriptorSet2KHR(VkCommandBuffer commandBuffer, const VkPushDescriptorSetInfo* pPushDescriptorSetInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdPushDescriptorSet2KHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdPushDescriptorSet2KHR));
        if (resolved == nullptr) {
            unresolved("vkCmdPushDescriptorSet2KHR");
            return;
        }
        resolved(commandBuffer, pPushDescriptorSetInfo);
    }
    void on_vkCmdPushDescriptorSetWithTemplate2KHR(VkCommandBuffer commandBuffer, const VkPushDescriptorSetWithTemplateInfo* pPushDescriptorSetWithTemplateInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdPushDescriptorSetWithTemplate2KHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdPushDescriptorSetWithTemplate2KHR));
        if (resolved == nullptr) {
            unresolved("vkCmdPushDescriptorSetWithTemplate2KHR");
            return;
        }
        resolved(commandBuffer, pPushDescriptorSetWithTemplateInfo);
    }
    void on_vkCmdSetDepthBias2EXT(VkCommandBuffer commandBuffer, const VkDepthBiasInfoEXT* pDepthBiasInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetDepthBias2EXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetDepthBias2EXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetDepthBias2EXT");
            return;
        }
        resolved(commandBuffer, pDepthBiasInfo);
    }
    void on_vkCmdSetDescriptorBufferOffsets2EXT(VkCommandBuffer commandBuffer, const VkSetDescriptorBufferOffsetsInfoEXT* pSetDescriptorBufferOffsetsInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetDescriptorBufferOffsets2EXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetDescriptorBufferOffsets2EXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetDescriptorBufferOffsets2EXT");
            return;
        }
        resolved(commandBuffer, pSetDescriptorBufferOffsetsInfo);
    }
    void on_vkCmdSetSampleLocationsEXT(VkCommandBuffer commandBuffer, const VkSampleLocationsInfoEXT* pSampleLocationsInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdSetSampleLocationsEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetSampleLocationsEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdSetSampleLocationsEXT");
            return;
        }
        resolved(commandBuffer, pSampleLocationsInfo);
    }
    void on_vkCmdTraceRaysIndirect2KHR(VkCommandBuffer commandBuffer, VkDeviceAddress indirectDeviceAddress) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdTraceRaysIndirect2KHR>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdTraceRaysIndirect2KHR));
        if (resolved == nullptr) {
            unresolved("vkCmdTraceRaysIndirect2KHR");
            return;
        }
        resolved(commandBuffer, indirectDeviceAddress);
    }
    void on_vkCmdWriteBufferMarker2AMD(VkCommandBuffer commandBuffer, VkPipelineStageFlags2 stage, VkBuffer dstBuffer, VkDeviceSize dstOffset, uint32_t marker) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdWriteBufferMarker2AMD>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdWriteBufferMarker2AMD));
        if (resolved == nullptr) {
            unresolved("vkCmdWriteBufferMarker2AMD");
            return;
        }
        resolved(commandBuffer, stage, dstBuffer, dstOffset, marker);
    }
    void on_vkCmdWriteBufferMarkerAMD(VkCommandBuffer commandBuffer, VkPipelineStageFlagBits pipelineStage, VkBuffer dstBuffer, VkDeviceSize dstOffset, uint32_t marker) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdWriteBufferMarkerAMD));
        if (resolved == nullptr) {
            unresolved("vkCmdWriteBufferMarkerAMD");
            return;
        }
        resolved(commandBuffer, pipelineStage, dstBuffer, dstOffset, marker);
    }
    VkResult on_vkGetCalibratedTimestampsKHR(VkDevice device, uint32_t timestampCount, const VkCalibratedTimestampInfoKHR* pTimestampInfos, uint64_t* pTimestamps, uint64_t* pMaxDeviation) override {
        const auto resolved = reinterpret_cast<PFN_vkGetCalibratedTimestampsKHR>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetCalibratedTimestampsKHR));
        if (resolved == nullptr) {
            unresolved("vkGetCalibratedTimestampsKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, timestampCount, pTimestampInfos, pTimestamps, pMaxDeviation);
    }
    VkResult on_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR(VkPhysicalDevice physicalDevice, uint32_t* pTimeDomainCount, VkTimeDomainKHR* pTimeDomains) override {
        const auto resolved = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR>(instance_entry(reinterpret_cast<uint64_t>(physicalDevice), "vkGetPhysicalDeviceCalibrateableTimeDomainsKHR"));
        if (resolved == nullptr) {
            unresolved("vkGetPhysicalDeviceCalibrateableTimeDomainsKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(physicalDevice, pTimeDomainCount, pTimeDomains);
    }
    VkResult on_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR(VkPhysicalDevice physicalDevice, uint32_t* pPropertyCount, VkCooperativeMatrixPropertiesKHR* pProperties) override {
        const auto resolved = reinterpret_cast<PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR>(instance_entry(reinterpret_cast<uint64_t>(physicalDevice), "vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR"));
        if (resolved == nullptr) {
            unresolved("vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(physicalDevice, pPropertyCount, pProperties);
    }
    void on_vkGetPhysicalDeviceMultisamplePropertiesEXT(VkPhysicalDevice physicalDevice, VkSampleCountFlagBits samples, VkMultisamplePropertiesEXT* pMultisampleProperties) override {
        const auto resolved = reinterpret_cast<PFN_vkGetPhysicalDeviceMultisamplePropertiesEXT>(instance_entry(reinterpret_cast<uint64_t>(physicalDevice), "vkGetPhysicalDeviceMultisamplePropertiesEXT"));
        if (resolved == nullptr) {
            unresolved("vkGetPhysicalDeviceMultisamplePropertiesEXT");
            return;
        }
        resolved(physicalDevice, samples, pMultisampleProperties);
    }
    void on_vkGetShaderModuleCreateInfoIdentifierEXT(VkDevice device, const VkShaderModuleCreateInfo* pCreateInfo, VkShaderModuleIdentifierEXT* pIdentifier) override {
        const auto resolved = reinterpret_cast<PFN_vkGetShaderModuleCreateInfoIdentifierEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetShaderModuleCreateInfoIdentifierEXT));
        if (resolved == nullptr) {
            unresolved("vkGetShaderModuleCreateInfoIdentifierEXT");
            return;
        }
        resolved(device, pCreateInfo, pIdentifier);
    }
    void on_vkGetShaderModuleIdentifierEXT(VkDevice device, VkShaderModule shaderModule, VkShaderModuleIdentifierEXT* pIdentifier) override {
        const auto resolved = reinterpret_cast<PFN_vkGetShaderModuleIdentifierEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetShaderModuleIdentifierEXT));
        if (resolved == nullptr) {
            unresolved("vkGetShaderModuleIdentifierEXT");
            return;
        }
        resolved(device, shaderModule, pIdentifier);
    }
    void on_vkCmdExecuteGeneratedCommandsEXT(VkCommandBuffer commandBuffer, VkBool32 isPreprocessed, const VkGeneratedCommandsInfoEXT* pGeneratedCommandsInfo) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdExecuteGeneratedCommandsEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdExecuteGeneratedCommandsEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdExecuteGeneratedCommandsEXT");
            return;
        }
        resolved(commandBuffer, isPreprocessed, pGeneratedCommandsInfo);
    }
    void on_vkCmdPreprocessGeneratedCommandsEXT(VkCommandBuffer commandBuffer, const VkGeneratedCommandsInfoEXT* pGeneratedCommandsInfo, VkCommandBuffer stateCommandBuffer) override {
        const auto resolved = reinterpret_cast<PFN_vkCmdPreprocessGeneratedCommandsEXT>(device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdPreprocessGeneratedCommandsEXT));
        if (resolved == nullptr) {
            unresolved("vkCmdPreprocessGeneratedCommandsEXT");
            return;
        }
        resolved(commandBuffer, pGeneratedCommandsInfo, stateCommandBuffer);
    }
    VkResult on_vkCreateIndirectCommandsLayoutEXT(VkDevice device, const VkIndirectCommandsLayoutCreateInfoEXT* pCreateInfo, const VkAllocationCallbacks*, VkIndirectCommandsLayoutEXT* pIndirectCommandsLayout) override {
        const auto resolved = reinterpret_cast<PFN_vkCreateIndirectCommandsLayoutEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCreateIndirectCommandsLayoutEXT));
        if (resolved == nullptr) {
            unresolved("vkCreateIndirectCommandsLayoutEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pCreateInfo, nullptr, pIndirectCommandsLayout);
    }
    VkResult on_vkCreateIndirectExecutionSetEXT(VkDevice device, const VkIndirectExecutionSetCreateInfoEXT* pCreateInfo, const VkAllocationCallbacks*, VkIndirectExecutionSetEXT* pIndirectExecutionSet) override {
        const auto resolved = reinterpret_cast<PFN_vkCreateIndirectExecutionSetEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkCreateIndirectExecutionSetEXT));
        if (resolved == nullptr) {
            unresolved("vkCreateIndirectExecutionSetEXT");
            return VK_ERROR_DEVICE_LOST;
        }
        return resolved(device, pCreateInfo, nullptr, pIndirectExecutionSet);
    }
    void on_vkDestroyIndirectCommandsLayoutEXT(VkDevice device, VkIndirectCommandsLayoutEXT indirectCommandsLayout, const VkAllocationCallbacks*) override {
        const auto resolved = reinterpret_cast<PFN_vkDestroyIndirectCommandsLayoutEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkDestroyIndirectCommandsLayoutEXT));
        if (resolved == nullptr) {
            unresolved("vkDestroyIndirectCommandsLayoutEXT");
            return;
        }
        resolved(device, indirectCommandsLayout, nullptr);
    }
    void on_vkDestroyIndirectExecutionSetEXT(VkDevice device, VkIndirectExecutionSetEXT indirectExecutionSet, const VkAllocationCallbacks*) override {
        const auto resolved = reinterpret_cast<PFN_vkDestroyIndirectExecutionSetEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkDestroyIndirectExecutionSetEXT));
        if (resolved == nullptr) {
            unresolved("vkDestroyIndirectExecutionSetEXT");
            return;
        }
        resolved(device, indirectExecutionSet, nullptr);
    }
    void on_vkGetGeneratedCommandsMemoryRequirementsEXT(VkDevice device, const VkGeneratedCommandsMemoryRequirementsInfoEXT* pInfo, VkMemoryRequirements2* pMemoryRequirements) override {
        const auto resolved = reinterpret_cast<PFN_vkGetGeneratedCommandsMemoryRequirementsEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetGeneratedCommandsMemoryRequirementsEXT));
        if (resolved == nullptr) {
            unresolved("vkGetGeneratedCommandsMemoryRequirementsEXT");
            return;
        }
        resolved(device, pInfo, pMemoryRequirements);
    }
    void on_vkUpdateIndirectExecutionSetPipelineEXT(VkDevice device, VkIndirectExecutionSetEXT indirectExecutionSet, uint32_t executionSetWriteCount, const VkWriteIndirectExecutionSetPipelineEXT* pExecutionSetWrites) override {
        const auto resolved = reinterpret_cast<PFN_vkUpdateIndirectExecutionSetPipelineEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkUpdateIndirectExecutionSetPipelineEXT));
        if (resolved == nullptr) {
            unresolved("vkUpdateIndirectExecutionSetPipelineEXT");
            return;
        }
        resolved(device, indirectExecutionSet, executionSetWriteCount, pExecutionSetWrites);
    }
    void on_vkUpdateIndirectExecutionSetShaderEXT(VkDevice device, VkIndirectExecutionSetEXT indirectExecutionSet, uint32_t executionSetWriteCount, const VkWriteIndirectExecutionSetShaderEXT* pExecutionSetWrites) override {
        const auto resolved = reinterpret_cast<PFN_vkUpdateIndirectExecutionSetShaderEXT>(device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkUpdateIndirectExecutionSetShaderEXT));
        if (resolved == nullptr) {
            unresolved("vkUpdateIndirectExecutionSetShaderEXT");
            return;
        }
        resolved(device, indirectExecutionSet, executionSetWriteCount, pExecutionSetWrites);
    }

protected:
    // The entry point of a DeviceEntry, as vkGetDeviceProcAddr answered it for
    // the VkDevice that owns `handle` (that device, or a queue or command
    // buffer of it): null when no device owns `handle` or its device has none.
    virtual PFN_vkVoidFunction device_entry(uint64_t handle, DeviceEntry entry) = 0;
    // The entry point vkGetInstanceProcAddr answers for `name` on the
    // VkInstance that owns `handle` (that instance or a physical device of
    // it): null when no instance owns `handle` or its instance has none.
    virtual PFN_vkVoidFunction instance_entry(uint64_t handle, const char* name) = 0;
    // Called before a command whose object answered no entry point for it
    // returns without reaching the driver: the device is lost, as the
    // command's work or answer would otherwise be dropped unseen.
    virtual void unresolved(const char* name) = 0;
};

}  // namespace av::vkproto
