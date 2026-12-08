#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

namespace {

struct BoundsDriver {
    std::uint32_t push_limit = 128u;
    std::uint32_t pushes = 0u;
    std::uint32_t layouts_destroyed = 0u;
    std::uint32_t layouts_made = 0u;
    std::uint32_t result_reads = 0u;
    VkQueryResultFlags read_flags = 0u;
    std::uint32_t host_resets = 0u;
    std::uint32_t handle_size = 32u;
    std::uint32_t handle_reads = 0u;
    std::uint32_t pipelines_destroyed = 0u;
    std::uint32_t pipelines_made = 0u;
    std::uint32_t shaders_made = 0u;
    std::uint32_t host_copies = 0u;
    std::size_t descriptor_size = 32u;
    std::size_t descriptor_write = 64u;
    std::uint32_t descriptor_reads = 0u;
    const void *descriptor_target = nullptr;
    std::uint32_t layout_reads = 0u;
};

BoundsDriver bounds;

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
constexpr VkShaderStageFlags vertex = VK_SHADER_STAGE_VERTEX_BIT;

const std::uint32_t compute_nop[] = {
    0x07230203u, 0x00010600u, 0x00070000u, 0x00000005u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0003000eu,
    0x00000000u, 0x00000001u, 0x0005000fu, 0x00000005u, 0x00000001u, 0x6e69616du, 0x00000000u, 0x00060010u,
    0x00000001u, 0x00000011u, 0x00000001u, 0x00000001u, 0x00000001u, 0x00020013u, 0x00000002u, 0x00030021u,
    0x00000003u, 0x00000002u, 0x00050036u, 0x00000002u, 0x00000001u, 0x00000000u, 0x00000003u, 0x000200f8u,
    0x00000004u, 0x000100fdu, 0x00010038u};

const std::uint8_t constants[16] = {};

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{
    properties->properties = {};
    properties->properties.limits.maxPushConstantsSize = bounds.push_limit;
    for (auto *link = static_cast<VkBaseOutStructure *>(properties->pNext); link != nullptr; link = link->pNext) {
        if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_PROPERTIES_EXT) {
            auto *const sizes = reinterpret_cast<VkPhysicalDeviceDescriptorBufferPropertiesEXT *>(link);
            sizes->samplerDescriptorSize = bounds.descriptor_size;
            sizes->combinedImageSamplerDescriptorSize = bounds.descriptor_size;
            sizes->storageBufferDescriptorSize = bounds.descriptor_size / 2u;
        }
        if (link->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR) continue;
        reinterpret_cast<VkPhysicalDeviceRayTracingPipelinePropertiesKHR *>(link)->shaderGroupHandleSize = bounds.handle_size;
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo *,
                                                      const VkAllocationCallbacks *, VkPipelineLayout *layout)
{
    bounds.layouts_made++;
    *layout = reinterpret_cast<VkPipelineLayout>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks *)
{
    bounds.layouts_destroyed++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t,
                                              const void *)
{
    bounds.pushes++;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateQueryPool(VkDevice, const VkQueryPoolCreateInfo *, const VkAllocationCallbacks *,
                                                 VkQueryPool *pool)
{
    *pool = reinterpret_cast<VkQueryPool>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(VkDevice, VkQueryPool, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(VkDevice, VkQueryPool, uint32_t, uint32_t, size_t, void *,
                                                     VkDeviceSize, VkQueryResultFlags flags)
{
    bounds.result_reads++;
    bounds.read_flags = flags;
    return VK_NOT_READY;
}

VKAPI_ATTR void VKAPI_CALL vkResetQueryPool(VkDevice, VkQueryPool, uint32_t, uint32_t)
{
    bounds.host_resets++;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyPipeline(VkDevice, VkPipeline, const VkAllocationCallbacks *)
{
    bounds.pipelines_destroyed++;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                         const VkGraphicsPipelineCreateInfo *,
                                                         const VkAllocationCallbacks *, VkPipeline *pipelines)
{
    bounds.pipelines_made += count;
    for (uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateComputePipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                        const VkComputePipelineCreateInfo *,
                                                        const VkAllocationCallbacks *, VkPipeline *pipelines)
{
    bounds.pipelines_made += count;
    for (uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo *, const VkAllocationCallbacks *,
                                             VkImage *image)
{
    *image = reinterpret_cast<VkImage>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage, const VkAllocationCallbacks *) {}

VKAPI_ATTR void VKAPI_CALL vkGetImageSubresourceLayout(VkDevice, VkImage, const VkImageSubresource *, VkSubresourceLayout *)
{
    bounds.layout_reads++;
}

static VKAPI_ATTR void VKAPI_CALL fake_layout2(VkDevice, VkImage, const VkImageSubresource2 *, VkSubresourceLayout2 *)
{
    bounds.layout_reads++;
}

static VKAPI_ATTR void VKAPI_CALL fake_device_layout(VkDevice, const VkDeviceImageSubresourceInfo *, VkSubresourceLayout2 *)
{
    bounds.layout_reads++;
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_memory_to_image(VkDevice, const VkCopyMemoryToImageInfo *)
{
    bounds.host_copies++;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_image_to_memory(VkDevice, const VkCopyImageToMemoryInfo *)
{
    bounds.host_copies++;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_image_to_image(VkDevice, const VkCopyImageToImageInfo *)
{
    bounds.host_copies++;
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL fake_get_descriptor(VkDevice, const VkDescriptorGetInfoEXT *, size_t, void *descriptor)
{
    bounds.descriptor_reads++;
    bounds.descriptor_target = descriptor;
    std::memset(descriptor, 0xAB, bounds.descriptor_write);
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_create_shaders(VkDevice, uint32_t count, const VkShaderCreateInfoEXT *,
                                                          const VkAllocationCallbacks *, VkShaderEXT *shaders)
{
    bounds.shaders_made += count;
    for (uint32_t at = 0u; at < count; at++) shaders[at] = reinterpret_cast<VkShaderEXT>(av::fake_handle());
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_create_ray_tracing(VkDevice, VkDeferredOperationKHR deferred, VkPipelineCache,
                                                              uint32_t count, const VkRayTracingPipelineCreateInfoKHR *,
                                                              const VkAllocationCallbacks *, VkPipeline *pipelines)
{
    bounds.pipelines_made += count;
    for (uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(av::fake_handle());
    return deferred != VK_NULL_HANDLE ? VK_OPERATION_DEFERRED_KHR : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_group_handles(VkDevice, VkPipeline, uint32_t, uint32_t, size_t, void *)
{
    bounds.handle_reads++;
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL fake_push_constants2(VkCommandBuffer, const VkPushConstantsInfo *)
{
    bounds.pushes++;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{
    if (std::strcmp(name, "vkCmdPushConstants2KHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_push_constants2);
    if (std::strcmp(name, "vkCreateRayTracingPipelinesKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(&fake_create_ray_tracing);
    if (std::strcmp(name, "vkCopyMemoryToImageEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_memory_to_image);
    if (std::strcmp(name, "vkCopyImageToMemoryEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_image_to_memory);
    if (std::strcmp(name, "vkCopyImageToImageEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_image_to_image);
    if (std::strcmp(name, "vkGetImageSubresourceLayout2KHR") == 0 || std::strcmp(name, "vkGetImageSubresourceLayout2EXT") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(&fake_layout2);
    if (std::strcmp(name, "vkGetDeviceImageSubresourceLayoutKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(&fake_device_layout);
    if (std::strcmp(name, "vkGetDescriptorEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_get_descriptor);
    if (std::strcmp(name, "vkCreateShadersEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_create_shaders);
    if (std::strcmp(name, "vkGetRayTracingShaderGroupHandlesKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(&fake_group_handles);
    return nullptr;
}

}

namespace {

struct Rig : av::VulkanWireRig {
    Rig()
    {
        av::fake_vulkan = av::FakeVulkanDriver{};
        av::fake_vulkan.families = 1u;
        av::fake_vulkan.family_flags[0] = universal;
        bounds = BoundsDriver{};
        CHECK(serve_device());
    }

    std::uint64_t recorder() { return command_buffer(pool(0u)); }

    std::uint64_t pipeline_layout(const VkPushConstantRange *ranges, std::uint32_t count)
    {
        av::WireWriter writer = frame();
        writer.write_pod(device);
        VkPipelineLayoutCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        create.pushConstantRangeCount = count;
        create.pPushConstantRanges = ranges;
        av::vkproto::serialize_VkPipelineLayoutCreateInfo(writer, identity(), create);
        if (!send(av::vkproto::kCmd_vkCreatePipelineLayout, writer) || result() != VK_SUCCESS) return 0u;
        return answered_handle();
    }

    bool push(std::uint64_t recorder_handle, std::uint64_t layout, VkShaderStageFlags stages, std::uint32_t offset,
              std::uint32_t size)
    {
        av::WireWriter writer = frame();
        writer.write_pod(recorder_handle);
        writer.write_pod(layout);
        writer.write_pod(stages);
        writer.write_pod(offset);
        writer.write_pod(size);
        const std::uint8_t values[256] = {};
        writer.write(values, size);
        return send(av::vkproto::kCmd_vkCmdPushConstants, writer);
    }

    std::uint64_t query_pool(std::uint32_t queries) { return VulkanWireRig::query_pool(VK_QUERY_TYPE_TIMESTAMP, queries); }

    bool read_results(std::uint64_t pool, std::uint32_t first, std::uint32_t count, std::uint64_t bytes,
                      std::uint64_t stride, VkQueryResultFlags flags)
    {
        av::WireWriter writer = frame();
        writer.write_pod(device);
        writer.write_pod(pool);
        writer.write_pod(first);
        writer.write_pod(count);
        writer.write_pod(bytes);
        writer.write_pod(stride);
        writer.write_pod(flags);
        return send(av::vkproto::kCmd_vkGetQueryPoolResults, writer);
    }

    bool host_reset(std::uint64_t pool, std::uint32_t first, std::uint32_t count)
    {
        av::WireWriter writer = frame();
        writer.write_pod(device);
        writer.write_pod(pool);
        writer.write_pod(first);
        writer.write_pod(count);
        return send(av::vkproto::kCmd_vkResetQueryPool, writer);
    }

    VkResult ray_tracing(std::uint32_t groups, const VkPipeline *libraries, std::uint32_t library_count, VkPipeline &made,
                         VkDeferredOperationKHR deferred = VK_NULL_HANDLE, VkPipelineCreateFlags flags = 0u)
    {
        VkPipelineLibraryCreateInfoKHR linked = {};
        linked.sType = VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR;
        linked.libraryCount = library_count;
        linked.pLibraries = libraries;
        VkRayTracingPipelineCreateInfoKHR create = {};
        create.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
        create.flags = flags;
        create.groupCount = groups;
        create.pLibraryInfo = library_count != 0u ? &linked : nullptr;
        return backend().on_vkCreateRayTracingPipelinesKHR(as_device(), deferred, VK_NULL_HANDLE, 1u, &create, nullptr,
                                                           &made);
    }

    VkResult group_handles(VkPipeline pipeline, std::uint32_t first, std::uint32_t count, std::size_t bytes)
    {
        std::uint8_t data[256] = {};
        return backend().on_vkGetRayTracingShaderGroupHandlesKHR(as_device(), pipeline, first, count, bytes, data);
    }

    VkResult compute(const VkSpecializationInfo &special, VkPipeline &made)
    {
        VkComputePipelineCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        create.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        create.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        create.stage.module = reinterpret_cast<VkShaderModule>(std::uintptr_t{0x77});
        create.stage.pSpecializationInfo = &special;
        return backend().on_vkCreateComputePipelines(as_device(), VK_NULL_HANDLE, 1u, &create, nullptr, &made);
    }

    VkResult graphics(const VkSpecializationInfo &special, VkPipeline &made)
    {
        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].pSpecializationInfo = &special;
        VkGraphicsPipelineCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        create.stageCount = 2u;
        create.pStages = stages;
        return backend().on_vkCreateGraphicsPipelines(as_device(), VK_NULL_HANDLE, 1u, &create, nullptr, &made);
    }

    VkResult ray_stage(const VkSpecializationInfo &special, VkPipeline &made)
    {
        VkPipelineShaderStageCreateInfo stage = {};
        stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR;
        stage.pSpecializationInfo = &special;
        VkRayTracingPipelineCreateInfoKHR create = {};
        create.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
        create.stageCount = 1u;
        create.pStages = &stage;
        return backend().on_vkCreateRayTracingPipelinesKHR(as_device(), VK_NULL_HANDLE, VK_NULL_HANDLE, 1u, &create,
                                                           nullptr, &made);
    }

    VkResult shader_object(const VkSpecializationInfo &special, VkShaderEXT &made)
    {
        VkShaderCreateInfoEXT create = {};
        create.sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT;
        create.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        create.codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT;
        create.codeSize = sizeof compute_nop;
        create.pCode = compute_nop;
        create.pName = "main";
        create.pSpecializationInfo = &special;
        return backend().on_vkCreateShadersEXT(as_device(), 1u, &create, nullptr, &made);
    }

    VkImage host_image(VkFormat format = VK_FORMAT_R8G8B8A8_UNORM)
    {
        VkImageCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        create.imageType = VK_IMAGE_TYPE_2D;
        create.format = format;
        create.extent = {16u, 16u, 1u};
        create.mipLevels = 2u;
        create.arrayLayers = 2u;
        create.samples = VK_SAMPLE_COUNT_1_BIT;
        create.usage = VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT;
        VkImage made = VK_NULL_HANDLE;
        return backend().on_vkCreateImage(as_device(), &create, nullptr, &made) == VK_SUCCESS ? made : VK_NULL_HANDLE;
    }

    VkResult upload(VkImage image, VkOffset3D offset, VkExtent3D extent, std::uint32_t level = 0u,
                    VkHostImageCopyFlags flags = 0u)
    {
        std::uint8_t texels[16u * 16u * 4u] = {};
        VkMemoryToImageCopy region = {};
        region.sType = VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY;
        region.pHostPointer = texels;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0u, 1u};
        region.imageOffset = offset;
        region.imageExtent = extent;
        VkCopyMemoryToImageInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO;
        info.flags = flags;
        info.dstImage = image;
        info.dstImageLayout = VK_IMAGE_LAYOUT_GENERAL;
        info.regionCount = 1u;
        info.pRegions = &region;
        return backend().on_vkCopyMemoryToImageEXT(as_device(), &info);
    }

    VkResult download(VkImage image, VkOffset3D offset, VkExtent3D extent)
    {
        std::uint8_t texels[16u * 16u * 4u] = {};
        VkImageToMemoryCopy region = {};
        region.sType = VK_STRUCTURE_TYPE_IMAGE_TO_MEMORY_COPY;
        region.pHostPointer = texels;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
        region.imageOffset = offset;
        region.imageExtent = extent;
        VkCopyImageToMemoryInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_MEMORY_INFO;
        info.srcImage = image;
        info.srcImageLayout = VK_IMAGE_LAYOUT_GENERAL;
        info.regionCount = 1u;
        info.pRegions = &region;
        return backend().on_vkCopyImageToMemoryEXT(as_device(), &info);
    }

    VkResult between(VkImage source, VkImage target, const VkImageCopy2 &region)
    {
        VkCopyImageToImageInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_IMAGE_INFO;
        info.srcImage = source;
        info.srcImageLayout = VK_IMAGE_LAYOUT_GENERAL;
        info.dstImage = target;
        info.dstImageLayout = VK_IMAGE_LAYOUT_GENERAL;
        info.regionCount = 1u;
        info.pRegions = &region;
        return backend().on_vkCopyImageToImageEXT(as_device(), &info);
    }

    void descriptor(std::uint8_t *into, std::size_t bytes)
    {
        const VkSampler sampler = reinterpret_cast<VkSampler>(std::uintptr_t{0x5A});
        VkDescriptorGetInfoEXT info = {};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT;
        info.type = VK_DESCRIPTOR_TYPE_SAMPLER;
        info.data.pSampler = &sampler;
        backend().on_vkGetDescriptorEXT(as_device(), &info, bytes, into);
    }

    void layout(VkImage image, VkImageAspectFlags aspect, std::uint32_t level, std::uint32_t layer)
    {
        const VkImageSubresource subresource = {aspect, level, layer};
        VkSubresourceLayout made = {};
        backend().on_vkGetImageSubresourceLayout(as_device(), image, &subresource, &made);
        VkImageSubresource2 wide = {};
        wide.sType = VK_STRUCTURE_TYPE_IMAGE_SUBRESOURCE_2;
        wide.imageSubresource = subresource;
        VkSubresourceLayout2 wide_made = {};
        wide_made.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_LAYOUT_2;
        backend().on_vkGetImageSubresourceLayout2KHR(as_device(), image, &wide, &wide_made);
        backend().on_vkGetImageSubresourceLayout2EXT(as_device(), image, &wide, &wide_made);
    }

    VkDevice as_device() const { return reinterpret_cast<VkDevice>(static_cast<std::uintptr_t>(device)); }

    void push2(std::uint64_t recorder_handle, std::uint64_t layout, std::uint32_t offset, std::uint32_t size)
    {
        const std::uint8_t values[256] = {};
        VkPushConstantsInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PUSH_CONSTANTS_INFO;
        info.layout = reinterpret_cast<VkPipelineLayout>(layout);
        info.stageFlags = vertex;
        info.offset = offset;
        info.size = size;
        info.pValues = values;
        backend().on_vkCmdPushConstants2KHR(reinterpret_cast<VkCommandBuffer>(recorder_handle), &info);
    }
};

}

TEST(vulkan_guest_bounds, a_push_inside_its_layout_and_the_device_limit_reaches_the_driver)
{ Rig rig;
  const VkPushConstantRange ranges[1] = {{vertex, 0u, 128u}};
  const std::uint64_t layout = rig.pipeline_layout(ranges, 1u);
  CHECK(layout != 0u);
  const std::uint64_t recorder = rig.recorder();
  CHECK(rig.push(recorder, layout, vertex, 0u, 128u));
  CHECK(rig.push(recorder, layout, vertex, 64u, 16u));
  CHECK_EQ(bounds.pushes, 2u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_layout_whose_push_range_passes_the_device_limit_never_reaches_the_driver)
{ Rig rig;
  const VkPushConstantRange past[1] = {{VK_SHADER_STAGE_ALL, 0u, 0x10000u}};
  CHECK_EQ(rig.pipeline_layout(past, 1u), 0u);
  CHECK_EQ(rig.result(), VK_ERROR_INITIALIZATION_FAILED);
  const VkPushConstantRange beyond[1] = {{vertex, 0u, 4096u}};
  CHECK_EQ(rig.pipeline_layout(beyond, 1u), 0u);
  CHECK_EQ(bounds.layouts_made, 0u);
  const VkPushConstantRange ranges[1] = {{vertex, 0u, 128u}};
  const std::uint64_t layout = rig.pipeline_layout(ranges, 1u);
  CHECK_EQ(bounds.layouts_made, 1u);
  CHECK(rig.push(rig.recorder(), layout, vertex, 128u, 16u));
  CHECK_EQ(bounds.pushes, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_push_outside_its_layout_s_ranges_is_refused)
{ Rig rig;
  const VkPushConstantRange ranges[1] = {{vertex, 0u, 16u}};
  const std::uint64_t layout = rig.pipeline_layout(ranges, 1u);
  CHECK(rig.push(rig.recorder(), layout, vertex, 8u, 16u));
  CHECK_EQ(bounds.pushes, 0u);
  CHECK(rig.backend().lost());
  Rig stage;
  const std::uint64_t other = stage.pipeline_layout(ranges, 1u);
  CHECK(stage.push(stage.recorder(), other, VK_SHADER_STAGE_FRAGMENT_BIT, 0u, 16u));
  CHECK_EQ(bounds.pushes, 0u);
  CHECK(stage.backend().lost()); }

TEST(vulkan_guest_bounds, on_vkCmdPushConstants2KHR_checks_the_same_range_and_refuses_a_wrapping_offset)
{ Rig rig;
  const VkPushConstantRange ranges[1] = {{vertex, 0u, 128u}};
  const std::uint64_t layout = rig.pipeline_layout(ranges, 1u);
  const std::uint64_t recorder = rig.recorder();
  rig.push2(recorder, layout, 0u, 128u);
  CHECK_EQ(bounds.pushes, 1u);
  CHECK(!rig.backend().lost());
  rig.push2(recorder, layout, 0xFFFFFFF0u, 32u);
  CHECK_EQ(bounds.pushes, 1u);
  CHECK(rig.backend().lost());
  Rig unnamed;
  unnamed.push2(unnamed.recorder(), 0u, 0u, 4u);
  CHECK_EQ(bounds.pushes, 0u);
  CHECK(unnamed.backend().lost()); }

TEST(vulkan_guest_bounds, a_destroyed_layout_s_ranges_are_forgotten)
{ Rig rig;
  const VkPushConstantRange ranges[1] = {{vertex, 0u, 64u}};
  const std::uint64_t layout = rig.pipeline_layout(ranges, 1u);
  const std::uint64_t recorder = rig.recorder();
  rig.backend().ended(layout);
  rig.push2(recorder, layout, 0u, 4u);
  CHECK_EQ(bounds.pushes, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_layout_with_more_push_ranges_than_stage_bits_never_reaches_the_driver)
{ Rig rig;
  VkPushConstantRange ranges[33] = {};
  for (VkPushConstantRange &range : ranges) range = {vertex, 0u, 4u};
  CHECK_EQ(rig.pipeline_layout(ranges, 33u), 0u);
  CHECK_EQ(rig.result(), VK_ERROR_INITIALIZATION_FAILED);
  CHECK_EQ(bounds.layouts_made, 0u);
  CHECK_EQ(bounds.layouts_destroyed, 0u); }

TEST(vulkan_guest_bounds, on_vkGetQueryPoolResults_with_too_small_a_buffer_for_its_stride_never_reaches_the_driver)
{ Rig rig;
  const std::uint64_t pool = rig.query_pool(1000u);
  CHECK(pool != 0u);
  CHECK(rig.read_results(pool, 0u, 1000u, 8u, 4096u, VK_QUERY_RESULT_64_BIT));
  CHECK_EQ(bounds.result_reads, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_result_read_past_the_end_of_its_pool_never_reaches_the_driver)
{ Rig rig;
  const std::uint64_t pool = rig.query_pool(4u);
  CHECK(rig.read_results(pool, 2u, 4u, 4096u, 8u, VK_QUERY_RESULT_64_BIT));
  CHECK_EQ(bounds.result_reads, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_result_read_inside_its_pool_reaches_the_driver_without_the_wait_bit)
{ Rig rig;
  const std::uint64_t pool = rig.query_pool(4u);
  CHECK(rig.read_results(pool, 0u, 4u, 32u, 8u, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
  CHECK_EQ(bounds.result_reads, 1u);
  CHECK_EQ(bounds.read_flags, VkQueryResultFlags{VK_QUERY_RESULT_64_BIT});
  CHECK_EQ(rig.result(), VK_NOT_READY);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_guest_bounds, on_vkResetQueryPool_past_the_end_of_its_pool_never_reaches_the_driver)
{ Rig rig;
  const std::uint64_t pool = rig.query_pool(4u);
  CHECK(rig.host_reset(pool, 0u, 4u));
  CHECK_EQ(bounds.host_resets, 1u);
  CHECK(!rig.backend().lost());
  CHECK(rig.host_reset(pool, 3u, 2u));
  CHECK_EQ(bounds.host_resets, 1u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_destroyed_query_pool_is_forgotten)
{ Rig rig;
  const std::uint64_t pool = rig.query_pool(4u);
  rig.backend().ended(pool);
  rig.backend().on_vkResetQueryPool(reinterpret_cast<VkDevice>(av::VulkanWireRig::device),
                                    reinterpret_cast<VkQueryPool>(pool), 0u, 1u);
  CHECK_EQ(bounds.host_resets, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_guest_bounds, on_vkGetRayTracingShaderGroupHandlesKHR_inside_its_pipeline_and_buffer_reaches_the_driver)
{ Rig rig;
  VkPipeline pipeline = VK_NULL_HANDLE;
  CHECK_EQ(rig.ray_tracing(4u, nullptr, 0u, pipeline), VK_SUCCESS);
  CHECK_EQ(rig.group_handles(pipeline, 0u, 4u, 4u * bounds.handle_size), VK_SUCCESS);
  CHECK_EQ(rig.group_handles(pipeline, 3u, 1u, bounds.handle_size), VK_SUCCESS);
  CHECK_EQ(bounds.handle_reads, 2u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_group_handle_read_with_too_small_a_buffer_never_reaches_the_driver)
{ Rig rig;
  VkPipeline pipeline = VK_NULL_HANDLE;
  CHECK_EQ(rig.ray_tracing(4u, nullptr, 0u, pipeline), VK_SUCCESS);
  CHECK_EQ(rig.group_handles(pipeline, 0u, 4u, 8u), VK_ERROR_DEVICE_LOST);
  CHECK_EQ(bounds.handle_reads, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_group_handle_read_past_its_pipelines_groups_never_reaches_the_driver)
{ Rig rig;
  VkPipeline library = VK_NULL_HANDLE;
  CHECK_EQ(rig.ray_tracing(2u, nullptr, 0u, library, VK_NULL_HANDLE, VK_PIPELINE_CREATE_LIBRARY_BIT_KHR), VK_SUCCESS);
  VkPipeline pipeline = VK_NULL_HANDLE;
  CHECK_EQ(rig.ray_tracing(1u, &library, 1u, pipeline), VK_SUCCESS);
  CHECK_EQ(rig.group_handles(pipeline, 2u, 1u, 256u), VK_SUCCESS);
  CHECK_EQ(rig.group_handles(pipeline, 2u, 2u, 256u), VK_ERROR_DEVICE_LOST);
  CHECK_EQ(bounds.handle_reads, 1u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_ray_tracing_pipeline_linking_a_library_never_made_is_refused_before_the_driver_is_asked)
{ Rig rig;
  const VkPipeline stranger = reinterpret_cast<VkPipeline>(std::uintptr_t{0xBAD0});
  VkPipeline pipeline = VK_NULL_HANDLE;
  CHECK_EQ(rig.ray_tracing(1u, &stranger, 1u, pipeline), VK_ERROR_INITIALIZATION_FAILED);
  CHECK(pipeline == VK_NULL_HANDLE);
  CHECK_EQ(bounds.pipelines_made, 0u);
  CHECK_EQ(bounds.pipelines_destroyed, 0u); }

TEST(vulkan_guest_bounds, a_ray_tracing_pipeline_whose_groups_count_past_32_bits_with_its_library_is_destroyed_and_refused)
{ Rig rig;
  VkPipeline library = VK_NULL_HANDLE;
  CHECK_EQ(rig.ray_tracing(0xFFFFFFFFu, nullptr, 0u, library, VK_NULL_HANDLE, VK_PIPELINE_CREATE_LIBRARY_BIT_KHR),
           VK_SUCCESS);
  VkPipeline pipeline = VK_NULL_HANDLE;
  CHECK_EQ(rig.ray_tracing(1u, &library, 1u, pipeline), VK_ERROR_INITIALIZATION_FAILED);
  CHECK(pipeline == VK_NULL_HANDLE);
  CHECK_EQ(bounds.pipelines_made, 2u);
  CHECK_EQ(bounds.pipelines_destroyed, 1u); }

TEST(vulkan_guest_bounds, a_deferred_ray_tracing_creation_is_made_at_once_and_answered_as_not_deferred)
{ Rig rig;
  VkPipeline pipeline = VK_NULL_HANDLE;
  const VkDeferredOperationKHR deferred = reinterpret_cast<VkDeferredOperationKHR>(std::uintptr_t{0xDEF0});
  CHECK_EQ(rig.ray_tracing(2u, nullptr, 0u, pipeline, deferred), VK_OPERATION_NOT_DEFERRED_KHR);
  CHECK_EQ(rig.group_handles(pipeline, 0u, 2u, 2u * bounds.handle_size), VK_SUCCESS);
  rig.backend().ended(reinterpret_cast<std::uint64_t>(pipeline));
  CHECK_EQ(rig.group_handles(pipeline, 0u, 1u, bounds.handle_size), VK_ERROR_DEVICE_LOST); }

namespace {

VkSpecializationInfo special_of(const VkSpecializationMapEntry *entries, std::uint32_t count)
{ VkSpecializationInfo info = {};
  info.mapEntryCount = count;
  info.pMapEntries = entries;
  info.dataSize = sizeof constants;
  info.pData = constants;
  return info; }

}

TEST(vulkan_guest_bounds, pipelines_and_shader_objects_whose_constants_lie_in_their_data_reach_the_driver)
{ Rig rig;
  const VkSpecializationMapEntry map[2] = {{0u, 0u, 4u}, {1u, 8u, 8u}};
  const VkSpecializationInfo special = special_of(map, 2u);
  VkPipeline pipeline = VK_NULL_HANDLE;
  CHECK_EQ(rig.compute(special, pipeline), VK_SUCCESS);
  CHECK_EQ(rig.graphics(special, pipeline), VK_SUCCESS);
  CHECK_EQ(rig.ray_stage(special, pipeline), VK_SUCCESS);
  VkShaderEXT shader = VK_NULL_HANDLE;
  CHECK_EQ(rig.shader_object(special, shader), VK_SUCCESS);
  CHECK_EQ(bounds.pipelines_made, 3u);
  CHECK_EQ(bounds.shaders_made, 1u); }

TEST(vulkan_guest_bounds, a_compute_pipeline_whose_constant_reads_past_its_data_never_reaches_the_driver)
{ Rig rig;
  const VkSpecializationMapEntry map[1] = {{0u, 12u, 8u}};
  VkPipeline pipeline = reinterpret_cast<VkPipeline>(std::uintptr_t{1});
  CHECK(rig.compute(special_of(map, 1u), pipeline) != VK_SUCCESS);
  CHECK(pipeline == VK_NULL_HANDLE);
  CHECK_EQ(bounds.pipelines_made, 0u); }

TEST(vulkan_guest_bounds, a_graphics_pipeline_that_repeats_a_constant_id_never_reaches_the_driver)
{ Rig rig;
  const VkSpecializationMapEntry map[2] = {{3u, 0u, 4u}, {3u, 4u, 4u}};
  VkPipeline pipeline = reinterpret_cast<VkPipeline>(std::uintptr_t{1});
  CHECK(rig.graphics(special_of(map, 2u), pipeline) != VK_SUCCESS);
  CHECK(pipeline == VK_NULL_HANDLE);
  CHECK_EQ(bounds.pipelines_made, 0u); }

TEST(vulkan_guest_bounds, a_ray_tracing_stage_whose_constant_wraps_never_reaches_the_driver)
{ Rig rig;
  const VkSpecializationMapEntry map[1] = {{0u, 0xFFFFFFFFu, 2u}};
  VkPipeline pipeline = reinterpret_cast<VkPipeline>(std::uintptr_t{1});
  CHECK(rig.ray_stage(special_of(map, 1u), pipeline) != VK_SUCCESS);
  CHECK(pipeline == VK_NULL_HANDLE);
  CHECK_EQ(bounds.pipelines_made, 0u); }

TEST(vulkan_guest_bounds, a_shader_object_whose_constant_reads_past_its_data_never_reaches_the_driver)
{ Rig rig;
  const VkSpecializationMapEntry map[1] = {{0u, 8u, ~std::size_t{0} - 4u}};
  VkShaderEXT shader = reinterpret_cast<VkShaderEXT>(std::uintptr_t{1});
  CHECK(rig.shader_object(special_of(map, 1u), shader) != VK_SUCCESS);
  CHECK(shader == VK_NULL_HANDLE);
  CHECK_EQ(bounds.shaders_made, 0u); }

namespace {

VkImageCopy2 copy_of(VkImageSubresourceLayers source, VkOffset3D from, VkImageSubresourceLayers target, VkOffset3D to,
                     VkExtent3D extent)
{ VkImageCopy2 region = {};
  region.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2;
  region.srcSubresource = source;
  region.srcOffset = from;
  region.dstSubresource = target;
  region.dstOffset = to;
  region.extent = extent;
  return region; }

constexpr VkImageSubresourceLayers first_layer = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};

}

TEST(vulkan_guest_bounds, host_image_copies_inside_their_images_reach_the_driver)
{ Rig rig;
  const VkImage image = rig.host_image();
  const VkImage twin = rig.host_image();
  CHECK(image != VK_NULL_HANDLE);
  CHECK_EQ(rig.upload(image, VkOffset3D{8, 8, 0}, VkExtent3D{8u, 8u, 1u}), VK_SUCCESS);
  CHECK_EQ(rig.upload(image, VkOffset3D{0, 0, 0}, VkExtent3D{8u, 8u, 1u}, 1u), VK_SUCCESS);
  CHECK_EQ(rig.download(image, VkOffset3D{0, 0, 0}, VkExtent3D{16u, 16u, 1u}), VK_SUCCESS);
  const VkImageSubresourceLayers both = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, VK_REMAINING_ARRAY_LAYERS};
  CHECK_EQ(rig.between(image, twin, copy_of(both, VkOffset3D{0, 0, 0}, both, VkOffset3D{4, 4, 0}, VkExtent3D{12u, 12u, 1u})),
           VK_SUCCESS);
  CHECK_EQ(bounds.host_copies, 4u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_host_upload_past_its_image_or_mip_levels_never_reaches_the_driver)
{ Rig rig;
  const VkImage image = rig.host_image();
  CHECK_EQ(rig.upload(image, VkOffset3D{12, 0, 0}, VkExtent3D{8u, 8u, 1u}), VK_ERROR_DEVICE_LOST);
  CHECK(rig.backend().lost());
  Rig again;
  const VkImage other = again.host_image();
  CHECK_EQ(again.upload(other, VkOffset3D{0, 0, 0}, VkExtent3D{16u, 16u, 1u}, 1u), VK_ERROR_DEVICE_LOST);
  CHECK_EQ(bounds.host_copies, 0u);
  CHECK(again.backend().lost()); }

TEST(vulkan_guest_bounds, a_host_download_past_its_image_never_reaches_the_driver)
{ Rig rig;
  const VkImage image = rig.host_image();
  CHECK_EQ(rig.download(image, VkOffset3D{0, 0, 0}, VkExtent3D{16u, 16u, 2u}), VK_ERROR_DEVICE_LOST);
  CHECK_EQ(bounds.host_copies, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_whole_subresource_memcpy_is_refused_without_losing_the_device)
{ Rig rig;
  const VkImage image = rig.host_image();
  CHECK_EQ(rig.upload(image, VkOffset3D{0, 0, 0}, VkExtent3D{16u, 16u, 1u}, 0u, VK_HOST_IMAGE_COPY_MEMCPY_EXT),
           VK_ERROR_INITIALIZATION_FAILED);
  CHECK_EQ(bounds.host_copies, 0u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_guest_bounds, an_image_to_image_copy_between_shapes_or_past_either_image_never_reaches_the_driver)
{ Rig rig;
  const VkImage image = rig.host_image();
  const VkImage twin = rig.host_image();
  const VkImage narrow = rig.host_image(VK_FORMAT_R8_UNORM);
  const VkExtent3D all = {16u, 16u, 1u};
  CHECK_EQ(rig.between(image, narrow, copy_of(first_layer, VkOffset3D{0, 0, 0}, first_layer, VkOffset3D{0, 0, 0}, all)),
           VK_ERROR_DEVICE_LOST);
  Rig past;
  const VkImage one = past.host_image();
  const VkImage two = past.host_image();
  CHECK_EQ(past.between(one, two, copy_of(first_layer, VkOffset3D{0, 0, 0}, first_layer, VkOffset3D{1, 0, 0}, all)),
           VK_ERROR_DEVICE_LOST);
  Rig layers;
  const VkImage left = layers.host_image();
  const VkImage right = layers.host_image();
  const VkImageSubresourceLayers rest = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, VK_REMAINING_ARRAY_LAYERS};
  const VkImageSubresourceLayers last = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, VK_REMAINING_ARRAY_LAYERS};
  CHECK_EQ(layers.between(left, right, copy_of(rest, VkOffset3D{0, 0, 0}, last, VkOffset3D{0, 0, 0}, all)),
           VK_ERROR_DEVICE_LOST);
  CHECK_EQ(bounds.host_copies, 0u);
  static_cast<void>(twin); }

TEST(vulkan_guest_bounds, a_descriptor_into_room_for_any_descriptor_is_written_by_the_driver_in_place)
{ Rig rig;
  std::uint8_t room[256] = {};
  rig.descriptor(room, sizeof room);
  CHECK_EQ(bounds.descriptor_reads, 1u);
  CHECK(bounds.descriptor_target == room);
  CHECK_EQ(room[63], 0xABu);
  CHECK_EQ(room[64], 0u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_descriptor_into_a_short_buffer_gets_only_the_bytes_it_asked_for)
{ Rig rig;
  std::uint8_t room[256] = {};
  rig.descriptor(room, 8u);
  CHECK_EQ(bounds.descriptor_reads, 1u);
  CHECK(bounds.descriptor_target != room);
  CHECK_EQ(room[7], 0xABu);
  CHECK_EQ(room[8], 0u);
  CHECK_EQ(room[63], 0u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_descriptor_into_no_bytes_or_with_unknown_sizes_never_reaches_the_driver)
{ Rig rig;
  std::uint8_t room[256] = {};
  rig.descriptor(room, 0u);
  CHECK_EQ(bounds.descriptor_reads, 0u);
  CHECK(rig.backend().lost());
  Rig unknown;
  bounds.descriptor_size = 0u;
  unknown.descriptor(room, sizeof room);
  CHECK_EQ(bounds.descriptor_reads, 0u);
  CHECK(unknown.backend().lost());
  Rig huge;
  bounds.descriptor_size = 1024u;
  huge.descriptor(room, sizeof room);
  CHECK_EQ(bounds.descriptor_reads, 0u);
  CHECK(huge.backend().lost()); }

TEST(vulkan_guest_bounds, a_subresource_layout_of_a_mip_and_layer_the_image_has_reaches_the_driver)
{ Rig rig;
  const VkImage image = rig.host_image();
  rig.layout(image, VK_IMAGE_ASPECT_COLOR_BIT, 1u, 1u);
  CHECK_EQ(bounds.layout_reads, 3u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_subresource_layout_past_the_images_mips_layers_or_planes_never_reaches_the_driver)
{ Rig rig;
  const VkImage image = rig.host_image();
  rig.layout(image, VK_IMAGE_ASPECT_COLOR_BIT, 2u, 0u);
  CHECK(rig.backend().lost());
  Rig layered;
  layered.layout(layered.host_image(), VK_IMAGE_ASPECT_COLOR_BIT, 0u, 2u);
  CHECK(layered.backend().lost());
  Rig planar;
  planar.layout(planar.host_image(), VK_IMAGE_ASPECT_PLANE_2_BIT, 0u, 0u);
  CHECK(planar.backend().lost());
  CHECK_EQ(bounds.layout_reads, 0u); }

namespace {

void device_layout(Rig &rig, VkFormat format, VkImageAspectFlags aspect, std::uint32_t level, std::uint32_t layer)
{ VkImageCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  create.imageType = VK_IMAGE_TYPE_2D;
  create.format = format;
  create.extent = {16u, 16u, 1u};
  create.mipLevels = 1u;
  create.arrayLayers = 1u;
  create.samples = VK_SAMPLE_COUNT_1_BIT;
  create.tiling = VK_IMAGE_TILING_LINEAR;
  create.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  VkImageSubresource2 subresource = {};
  subresource.sType = VK_STRUCTURE_TYPE_IMAGE_SUBRESOURCE_2;
  subresource.imageSubresource = {aspect, level, layer};
  VkDeviceImageSubresourceInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_SUBRESOURCE_INFO;
  info.pCreateInfo = &create;
  info.pSubresource = &subresource;
  VkSubresourceLayout2 made = {};
  made.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_LAYOUT_2;
  rig.backend().on_vkGetDeviceImageSubresourceLayoutKHR(rig.as_device(), &info, &made); }

}

TEST(vulkan_guest_bounds, a_device_subresource_layout_its_create_info_would_have_reaches_the_driver)
{ Rig rig;
  device_layout(rig, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u);
  CHECK_EQ(bounds.layout_reads, 1u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_guest_bounds, a_device_subresource_layout_past_its_create_info_never_reaches_the_driver)
{ Rig rig;
  device_layout(rig, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, 0x00FFFFFFu, 0u);
  CHECK(rig.backend().lost());
  Rig layered;
  device_layout(layered, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u);
  CHECK(layered.backend().lost());
  Rig planar;
  device_layout(planar, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, VK_IMAGE_ASPECT_PLANE_2_BIT, 0u, 0u);
  CHECK(planar.backend().lost());
  CHECK_EQ(bounds.layout_reads, 0u); }
