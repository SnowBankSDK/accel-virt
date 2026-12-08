#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

namespace {

struct StateDriver {
    std::uint32_t viewports = 0u;
    std::uint32_t scissors = 0u;
    std::uint32_t vertex_inputs = 0u;
    std::uint32_t sample_locations = 0u;
    std::uint32_t blends = 0u;
    std::uint32_t write_enables = 0u;
    std::uint32_t locations = 0u;
    std::uint32_t input_indices = 0u;
    std::uint32_t pipelines = 0u;
    std::uint32_t keys = 0u;
};

StateDriver state;

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{
    properties->properties = {};
    properties->properties.limits.maxViewports = 16u;
    properties->properties.limits.maxVertexInputBindings = 32u;
    properties->properties.limits.maxVertexInputAttributes = 32u;
    properties->properties.limits.maxColorAttachments = 8u;
    for (auto *link = static_cast<VkBaseOutStructure *>(properties->pNext); link != nullptr; link = link->pNext) {
        if (link->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT) continue;
        auto *const locations = reinterpret_cast<VkPhysicalDeviceSampleLocationsPropertiesEXT *>(link);
        locations->maxSampleLocationGridSize = {2u, 2u};
        locations->sampleLocationSampleCounts = VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT | VK_SAMPLE_COUNT_8_BIT;
    }
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetViewport(VkCommandBuffer, uint32_t, uint32_t, const VkViewport *)
{
    state.viewports++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetScissor(VkCommandBuffer, uint32_t, uint32_t, const VkRect2D *)
{
    state.scissors++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetViewportWithCount(VkCommandBuffer, uint32_t, const VkViewport *)
{
    state.viewports++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetScissorWithCount(VkCommandBuffer, uint32_t, const VkRect2D *)
{
    state.scissors++;
}

static VKAPI_ATTR void VKAPI_CALL fake_vertex_input(VkCommandBuffer, uint32_t, const VkVertexInputBindingDescription2EXT *,
                                                    uint32_t, const VkVertexInputAttributeDescription2EXT *)
{
    state.vertex_inputs++;
}

static VKAPI_ATTR void VKAPI_CALL fake_sample_locations(VkCommandBuffer, const VkSampleLocationsInfoEXT *)
{
    state.sample_locations++;
}

static VKAPI_ATTR void VKAPI_CALL fake_blend_enable(VkCommandBuffer, uint32_t, uint32_t, const VkBool32 *)
{
    state.blends++;
}

static VKAPI_ATTR void VKAPI_CALL fake_blend_equation(VkCommandBuffer, uint32_t, uint32_t, const VkColorBlendEquationEXT *)
{
    state.blends++;
}

static VKAPI_ATTR void VKAPI_CALL fake_write_mask(VkCommandBuffer, uint32_t, uint32_t, const VkColorComponentFlags *)
{
    state.blends++;
}

static VKAPI_ATTR void VKAPI_CALL fake_blend_advanced(VkCommandBuffer, uint32_t, uint32_t, const VkColorBlendAdvancedEXT *)
{
    state.blends++;
}

static VKAPI_ATTR void VKAPI_CALL fake_write_enable(VkCommandBuffer, uint32_t, const VkBool32 *)
{
    state.write_enables++;
}

static VKAPI_ATTR void VKAPI_CALL fake_locations(VkCommandBuffer, const VkRenderingAttachmentLocationInfo *)
{
    state.locations++;
}

static VKAPI_ATTR void VKAPI_CALL fake_input_indices(VkCommandBuffer, const VkRenderingInputAttachmentIndexInfo *)
{
    state.input_indices++;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                         const VkGraphicsPipelineCreateInfo *,
                                                         const VkAllocationCallbacks *, VkPipeline *pipelines)
{
    state.pipelines++;
    for (uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(std::uintptr_t{0xA00} + at);
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_pipeline_key(VkDevice, const VkPipelineCreateInfoKHR *, VkPipelineBinaryKeyKHR *)
{
    state.keys++;
    return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{
    struct Entry {
        const char        *name;
        PFN_vkVoidFunction function;
    };
    const Entry entries[] = {
        {"vkCmdSetVertexInputEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_vertex_input)},
        {"vkCmdSetSampleLocationsEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_sample_locations)},
        {"vkCmdSetColorBlendEnableEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_blend_enable)},
        {"vkCmdSetColorBlendEquationEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_blend_equation)},
        {"vkCmdSetColorWriteMaskEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_write_mask)},
        {"vkCmdSetColorBlendAdvancedEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_blend_advanced)},
        {"vkCmdSetColorWriteEnableEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_write_enable)},
        {"vkCmdSetViewportWithCountEXT", reinterpret_cast<PFN_vkVoidFunction>(&vkCmdSetViewportWithCount)},
        {"vkCmdSetScissorWithCountEXT", reinterpret_cast<PFN_vkVoidFunction>(&vkCmdSetScissorWithCount)},
        {"vkCmdSetRenderingAttachmentLocationsKHR", reinterpret_cast<PFN_vkVoidFunction>(&fake_locations)},
        {"vkCmdSetRenderingInputAttachmentIndicesKHR", reinterpret_cast<PFN_vkVoidFunction>(&fake_input_indices)},
        {"vkGetPipelineKeyKHR", reinterpret_cast<PFN_vkVoidFunction>(&fake_pipeline_key)},
    };
    for (const Entry &entry : entries)
        if (std::strcmp(name, entry.name) == 0) return entry.function;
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
        state = StateDriver{};
        CHECK(serve_device());
        recorder = reinterpret_cast<VkCommandBuffer>(static_cast<std::uintptr_t>(command_buffer(pool(0u))));
    }

    VkCommandBuffer recorder = VK_NULL_HANDLE;
};

const VkViewport viewports[17] = {};
const VkRect2D   scissors[17] = {};

}

TEST(vulkan_dynamic_state_bounds, viewports_and_scissors_inside_the_device_limit_reach_the_driver)
{ Rig rig;
  rig.backend().on_vkCmdSetViewport(rig.recorder, 0u, 16u, viewports);
  rig.backend().on_vkCmdSetScissor(rig.recorder, 15u, 1u, scissors);
  rig.backend().on_vkCmdSetViewportWithCount(rig.recorder, 16u, viewports);
  rig.backend().on_vkCmdSetScissorWithCountEXT(rig.recorder, 16u, scissors);
  CHECK_EQ(state.viewports, 2u);
  CHECK_EQ(state.scissors, 2u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_dynamic_state_bounds, a_viewport_past_the_device_limit_never_reaches_the_driver_and_loses_the_device)
{ const std::uint32_t firsts[] = {0x100000u, 16u, 0xFFFFFFFFu};
  for (const std::uint32_t first : firsts) {
      Rig rig;
      rig.backend().on_vkCmdSetViewport(rig.recorder, first, 1u, viewports);
      CHECK_EQ(state.viewports, 0u);
      CHECK(rig.backend().lost());
  }
  Rig many;
  many.backend().on_vkCmdSetViewport(many.recorder, 0u, 4096u, viewports);
  CHECK_EQ(state.viewports, 0u);
  CHECK(many.backend().lost()); }

TEST(vulkan_dynamic_state_bounds, every_scissor_and_counted_form_is_bounded_the_same_way)
{ Rig scissor;
  scissor.backend().on_vkCmdSetScissor(scissor.recorder, 1u, 16u, scissors);
  CHECK(scissor.backend().lost());
  Rig counted;
  counted.backend().on_vkCmdSetViewportWithCountEXT(counted.recorder, 17u, viewports);
  CHECK(counted.backend().lost());
  Rig counted_scissor;
  counted_scissor.backend().on_vkCmdSetScissorWithCount(counted_scissor.recorder, 17u, scissors);
  CHECK(counted_scissor.backend().lost());
  CHECK_EQ(state.viewports, 0u);
  CHECK_EQ(state.scissors, 0u); }

TEST(vulkan_dynamic_state_bounds, a_vertex_input_binding_past_the_device_bindings_never_reaches_the_driver)
{ Rig rig;
  VkVertexInputBindingDescription2EXT binding = {};
  binding.sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT;
  binding.binding = 31u;
  rig.backend().on_vkCmdSetVertexInputEXT(rig.recorder, 1u, &binding, 0u, nullptr);
  CHECK_EQ(state.vertex_inputs, 1u);
  CHECK(!rig.backend().lost());
  binding.binding = 0x40000000u;
  rig.backend().on_vkCmdSetVertexInputEXT(rig.recorder, 1u, &binding, 0u, nullptr);
  CHECK_EQ(state.vertex_inputs, 1u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_dynamic_state_bounds, sample_locations_the_grid_does_not_hold_never_reach_the_driver)
{ Rig rig;
  VkSampleLocationEXT at[4096] = {};
  VkSampleLocationsInfoEXT info = {};
  info.sType = VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT;
  info.sampleLocationsPerPixel = VK_SAMPLE_COUNT_4_BIT;
  info.sampleLocationGridSize = {2u, 2u};
  info.sampleLocationsCount = 16u;
  info.pSampleLocations = at;
  rig.backend().on_vkCmdSetSampleLocationsEXT(rig.recorder, &info);
  CHECK_EQ(state.sample_locations, 1u);
  CHECK(!rig.backend().lost());
  info.sampleLocationsCount = 4096u;
  rig.backend().on_vkCmdSetSampleLocationsEXT(rig.recorder, &info);
  CHECK_EQ(state.sample_locations, 1u);
  CHECK(rig.backend().lost());
  Rig unnamed;
  unnamed.backend().on_vkCmdSetSampleLocationsEXT(unnamed.recorder, nullptr);
  CHECK(unnamed.backend().lost()); }

TEST(vulkan_dynamic_state_bounds, colour_blend_state_past_the_device_attachments_never_reaches_the_driver)
{ const VkBool32 enables[9] = {};
  const VkColorBlendEquationEXT equations[9] = {};
  const VkColorComponentFlags masks[9] = {};
  const VkColorBlendAdvancedEXT advanced[9] = {};
  Rig rig;
  rig.backend().on_vkCmdSetColorBlendEnableEXT(rig.recorder, 0u, 8u, enables);
  rig.backend().on_vkCmdSetColorBlendEquationEXT(rig.recorder, 7u, 1u, equations);
  rig.backend().on_vkCmdSetColorWriteMaskEXT(rig.recorder, 4u, 4u, masks);
  rig.backend().on_vkCmdSetColorBlendAdvancedEXT(rig.recorder, 0u, 1u, advanced);
  rig.backend().on_vkCmdSetColorWriteEnableEXT(rig.recorder, 8u, enables);
  CHECK_EQ(state.blends, 4u);
  CHECK_EQ(state.write_enables, 1u);
  CHECK(!rig.backend().lost());
  Rig enable;
  enable.backend().on_vkCmdSetColorBlendEnableEXT(enable.recorder, 8u, 1u, enables);
  CHECK(enable.backend().lost());
  Rig equation;
  equation.backend().on_vkCmdSetColorBlendEquationEXT(equation.recorder, 0u, 9u, equations);
  CHECK(equation.backend().lost());
  Rig mask;
  mask.backend().on_vkCmdSetColorWriteMaskEXT(mask.recorder, 0xFFFFFFFFu, 2u, masks);
  CHECK(mask.backend().lost());
  Rig blend;
  blend.backend().on_vkCmdSetColorBlendAdvancedEXT(blend.recorder, 0x40000000u, 1u, advanced);
  CHECK(blend.backend().lost());
  Rig write;
  write.backend().on_vkCmdSetColorWriteEnableEXT(write.recorder, 9u, enables);
  CHECK(write.backend().lost());
  CHECK_EQ(state.blends, 0u);
  CHECK_EQ(state.write_enables, 0u); }

TEST(vulkan_dynamic_state_bounds, attachment_locations_and_input_indices_past_the_device_attachments_never_reach_the_driver)
{ Rig rig;
  const std::uint32_t map[9] = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
  VkRenderingAttachmentLocationInfo locations = {};
  locations.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_LOCATION_INFO;
  locations.colorAttachmentCount = 8u;
  locations.pColorAttachmentLocations = map;
  VkRenderingInputAttachmentIndexInfo indices = {};
  indices.sType = VK_STRUCTURE_TYPE_RENDERING_INPUT_ATTACHMENT_INDEX_INFO;
  indices.colorAttachmentCount = 8u;
  rig.backend().on_vkCmdSetRenderingAttachmentLocationsKHR(rig.recorder, &locations);
  rig.backend().on_vkCmdSetRenderingInputAttachmentIndicesKHR(rig.recorder, &indices);
  CHECK_EQ(state.locations, 1u);
  CHECK_EQ(state.input_indices, 1u);
  CHECK(!rig.backend().lost());
  Rig located;
  locations.colorAttachmentCount = 9u;
  located.backend().on_vkCmdSetRenderingAttachmentLocationsKHR(located.recorder, &locations);
  CHECK(located.backend().lost());
  Rig indexed;
  indices.colorAttachmentCount = 0x1000u;
  indexed.backend().on_vkCmdSetRenderingInputAttachmentIndicesKHR(indexed.recorder, &indices);
  CHECK(indexed.backend().lost());
  CHECK_EQ(state.locations, 0u);
  CHECK_EQ(state.input_indices, 0u); }

namespace {

VkResult create_graphics(Rig &rig, const VkGraphicsPipelineCreateInfo &create)
{ VkPipeline made[2] = {reinterpret_cast<VkPipeline>(std::uintptr_t{1}), reinterpret_cast<VkPipeline>(std::uintptr_t{1})};
  VkGraphicsPipelineCreateInfo both[2] = {};
  both[0].sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  both[1] = create;
  const VkResult result = rig.backend().on_vkCreateGraphicsPipelines(
      reinterpret_cast<VkDevice>(static_cast<std::uintptr_t>(rig.device)), VK_NULL_HANDLE, 2u, both, nullptr, made);
  if (result != VK_SUCCESS) CHECK(made[0] == VK_NULL_HANDLE && made[1] == VK_NULL_HANDLE);
  return result; }

}

TEST(vulkan_dynamic_state_bounds, a_graphics_pipeline_whose_state_fits_the_device_reaches_the_driver)
{ Rig rig;
  VkVertexInputBindingDescription binding = {31u, 16u, VK_VERTEX_INPUT_RATE_VERTEX};
  VkPipelineVertexInputStateCreateInfo vertex = {};
  vertex.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  vertex.vertexBindingDescriptionCount = 1u;
  vertex.pVertexBindingDescriptions = &binding;
  VkGraphicsPipelineCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  create.pVertexInputState = &vertex;
  CHECK_EQ(static_cast<int>(create_graphics(rig, create)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(state.pipelines, 1u); }

TEST(vulkan_dynamic_state_bounds, a_graphics_pipeline_whose_state_runs_past_the_device_never_reaches_the_driver)
{ Rig rig;
  VkVertexInputBindingDescription binding = {0x10000000u, 0x41414141u, VK_VERTEX_INPUT_RATE_VERTEX};
  VkPipelineVertexInputStateCreateInfo vertex = {};
  vertex.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  vertex.vertexBindingDescriptionCount = 1u;
  vertex.pVertexBindingDescriptions = &binding;
  VkGraphicsPipelineCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  create.pVertexInputState = &vertex;
  CHECK_EQ(static_cast<int>(create_graphics(rig, create)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  create.pVertexInputState = nullptr;
  VkPipelineColorBlendStateCreateInfo blend = {};
  blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  blend.attachmentCount = 4u;
  create.pColorBlendState = &blend;
  CHECK_EQ(static_cast<int>(create_graphics(rig, create)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(state.pipelines, 0u);
  CHECK(rig.sink().holding("a graphics pipeline's state names bindings, locations, viewports or attachments")); }

TEST(vulkan_dynamic_state_bounds, a_pipeline_key_for_graphics_state_past_the_device_never_reaches_the_driver)
{ Rig rig;
  VkPipelineViewportStateCreateInfo viewport = {};
  viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  viewport.viewportCount = 1000u;
  VkGraphicsPipelineCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  VkPipelineCreateInfoKHR info = {};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_INFO_KHR;
  info.pNext = &create;
  VkPipelineBinaryKeyKHR key = {};
  key.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR;
  const VkDevice host = reinterpret_cast<VkDevice>(static_cast<std::uintptr_t>(rig.device));
  CHECK_EQ(static_cast<int>(rig.backend().on_vkGetPipelineKeyKHR(host, &info, &key)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(state.keys, 1u);
  create.pViewportState = &viewport;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkGetPipelineKeyKHR(host, &info, &key)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(state.keys, 1u); }
