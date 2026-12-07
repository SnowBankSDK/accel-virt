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
};

BoundsDriver bounds;

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
constexpr VkShaderStageFlags vertex = VK_SHADER_STAGE_VERTEX_BIT;

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{
    properties->properties = {};
    properties->properties.limits.maxPushConstantsSize = bounds.push_limit;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo *,
                                                      const VkAllocationCallbacks *, VkPipelineLayout *layout)
{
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

static VKAPI_ATTR void VKAPI_CALL fake_push_constants2(VkCommandBuffer, const VkPushConstantsInfo *)
{
    bounds.pushes++;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{
    if (std::strcmp(name, "vkCmdPushConstants2KHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_push_constants2);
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

TEST(vulkan_guest_bounds, on_vkCmdPushConstants_past_the_device_limit_never_reaches_the_driver_and_loses_the_device)
{ Rig rig;
  const VkPushConstantRange ranges[1] = {{vertex, 0u, 4096u}};
  const std::uint64_t layout = rig.pipeline_layout(ranges, 1u);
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

TEST(vulkan_guest_bounds, a_layout_with_more_push_ranges_than_stage_bits_is_not_kept)
{ Rig rig;
  VkPushConstantRange ranges[33] = {};
  for (VkPushConstantRange &range : ranges) range = {vertex, 0u, 4u};
  CHECK_EQ(rig.pipeline_layout(ranges, 33u), 0u);
  CHECK_EQ(rig.result(), VK_ERROR_OUT_OF_HOST_MEMORY);
  CHECK_EQ(bounds.layouts_destroyed, 1u); }
