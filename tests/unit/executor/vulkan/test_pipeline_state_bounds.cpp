#include "executor/vulkan/pipeline_state_bounds.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::PipelineStateBounds;

namespace {

struct Learnt {
    VkPhysicalDeviceSampleLocationsPropertiesEXT locations = {};
    VkPhysicalDeviceProperties2                  properties = {};

    Learnt(std::uint32_t viewports, std::uint32_t bindings, std::uint32_t attributes, std::uint32_t colors)
    {
        locations.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT;
        locations.maxSampleLocationGridSize = {2u, 2u};
        locations.sampleLocationSampleCounts = VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT | VK_SAMPLE_COUNT_8_BIT;
        properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties.pNext = &locations;
        properties.properties.limits.maxViewports = viewports;
        properties.properties.limits.maxVertexInputBindings = bindings;
        properties.properties.limits.maxVertexInputAttributes = attributes;
        properties.properties.limits.maxColorAttachments = colors;
    }
};

VkSampleLocationsInfoEXT locations_of(VkSampleCountFlagBits per_pixel, VkExtent2D grid, std::uint32_t count,
                                      const VkSampleLocationEXT *at)
{ VkSampleLocationsInfoEXT info = {};
  info.sType = VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT;
  info.sampleLocationsPerPixel = per_pixel;
  info.sampleLocationGridSize = grid;
  info.sampleLocationsCount = count;
  info.pSampleLocations = at;
  return info; }

}

TEST(pipeline_state_bounds, nothing_is_admitted_before_the_device_limits_are_learnt)
{ PipelineStateBounds bounds;
  CHECK(!bounds.viewports(0u, 1u));
  CHECK(!bounds.attachments(0u, 1u));
  CHECK(bounds.viewports(0u, 0u));
  CHECK(bounds.invariants_hold()); }

TEST(pipeline_state_bounds, a_viewport_range_must_end_inside_the_device_viewports_without_wrapping)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 32u, 32u, 8u).properties);
  CHECK(bounds.viewports(0u, 16u));
  CHECK(bounds.viewports(15u, 1u));
  CHECK(bounds.viewports(16u, 0u));
  CHECK(!bounds.viewports(16u, 1u));
  CHECK(!bounds.viewports(0u, 17u));
  CHECK(!bounds.viewports(0x100000u, 1u));
  CHECK(!bounds.viewports(1u, 0xFFFFFFFFu));
  CHECK(!bounds.viewports(0xFFFFFFFFu, 2u));
  CHECK(bounds.invariants_hold()); }

TEST(pipeline_state_bounds, limits_above_the_drivers_state_arrays_are_capped)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(1000u, 1000u, 1000u, 1000u).properties);
  CHECK(bounds.viewports(0u, PipelineStateBounds::most_viewports));
  CHECK(!bounds.viewports(0u, PipelineStateBounds::most_viewports + 1u));
  CHECK(bounds.attachments(0u, PipelineStateBounds::most_color_attachments));
  CHECK(!bounds.attachments(PipelineStateBounds::most_color_attachments, 1u));
  CHECK(bounds.invariants_hold()); }

TEST(pipeline_state_bounds, a_colour_attachment_range_is_bounded_by_the_device_colour_attachments)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 32u, 32u, 4u).properties);
  CHECK(bounds.attachments(0u, 4u));
  CHECK(bounds.attachments(3u, 1u));
  CHECK(!bounds.attachments(3u, 2u));
  CHECK(!bounds.attachments(4u, 1u));
  CHECK(!bounds.attachments(0xFFFFFFFFu, 1u)); }

TEST(pipeline_state_bounds, a_dynamic_vertex_input_names_only_bindings_and_locations_the_device_has)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 4u, 8u, 8u).properties);
  VkVertexInputBindingDescription2EXT bindings[2] = {};
  bindings[0].binding = 0u;
  bindings[1].binding = 3u;
  VkVertexInputAttributeDescription2EXT attributes[2] = {};
  attributes[0].location = 7u;
  attributes[0].binding = 3u;
  attributes[1].location = 0u;
  CHECK(bounds.vertex_input(bindings, 2u, attributes, 2u));
  CHECK(bounds.vertex_input(nullptr, 0u, nullptr, 0u));
  bindings[1].binding = 4u;
  CHECK(!bounds.vertex_input(bindings, 2u, attributes, 2u));
  bindings[1].binding = 0x40000000u;
  CHECK(!bounds.vertex_input(bindings, 2u, attributes, 2u));
  bindings[1].binding = 1u;
  attributes[0].location = 8u;
  CHECK(!bounds.vertex_input(bindings, 2u, attributes, 2u));
  attributes[0].location = 0u;
  attributes[1].binding = 4u;
  CHECK(!bounds.vertex_input(bindings, 2u, attributes, 2u));
  attributes[1].binding = 0u;
  CHECK(!bounds.vertex_input(bindings, 5u, attributes, 2u));
  CHECK(!bounds.vertex_input(bindings, 2u, attributes, 9u));
  CHECK(!bounds.vertex_input(nullptr, 1u, attributes, 2u));
  CHECK(!bounds.vertex_input(bindings, 2u, nullptr, 1u)); }

TEST(pipeline_state_bounds, sample_locations_must_be_their_grid_of_one_offered_sample_count)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 32u, 32u, 8u).properties);
  VkSampleLocationEXT at[64] = {};
  CHECK(bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_4_BIT, {2u, 2u}, 16u, at)));
  CHECK(bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_8_BIT, {2u, 2u}, 32u, at)));
  CHECK(bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_2_BIT, {1u, 1u}, 2u, at)));
  CHECK(!bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_4_BIT, {2u, 2u}, 4096u, at)));
  CHECK(!bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_4_BIT, {2u, 2u}, 15u, at)));
  CHECK(!bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_4_BIT, {4u, 1u}, 16u, at)));
  CHECK(!bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_4_BIT, {1u, 4u}, 16u, at)));
  CHECK(!bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_16_BIT, {1u, 1u}, 16u, at)));
  CHECK(!bounds.sample_locations(locations_of(static_cast<VkSampleCountFlagBits>(6u), {1u, 1u}, 6u, at)));
  CHECK(!bounds.sample_locations(locations_of(static_cast<VkSampleCountFlagBits>(0u), {1u, 1u}, 0u, at)));
  CHECK(!bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_4_BIT, {2u, 2u}, 16u, nullptr))); }

TEST(pipeline_state_bounds, sample_locations_are_refused_when_the_device_offers_none)
{ PipelineStateBounds bounds;
  Learnt none(16u, 32u, 32u, 8u);
  none.properties.pNext = nullptr;
  bounds.learn(none.properties);
  VkSampleLocationEXT at[4] = {};
  CHECK(!bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_4_BIT, {1u, 1u}, 4u, at))); }

TEST(pipeline_state_bounds, a_grid_bigger_than_the_drivers_location_array_is_refused_even_if_the_device_reports_it)
{ PipelineStateBounds bounds;
  Learnt wide(16u, 32u, 32u, 8u);
  wide.locations.maxSampleLocationGridSize = {4u, 4u};
  wide.locations.sampleLocationSampleCounts = 0xFFFFFFFFu;
  bounds.learn(wide.properties);
  VkSampleLocationEXT at[128] = {};
  CHECK(bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_2_BIT, {4u, 4u}, 32u, at)));
  CHECK(!bounds.sample_locations(locations_of(VK_SAMPLE_COUNT_4_BIT, {4u, 4u}, 64u, at)));
  CHECK(bounds.invariants_hold()); }

TEST(pipeline_state_bounds, attachment_locations_map_only_into_the_device_colour_attachments)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 32u, 32u, 4u).properties);
  std::uint32_t map[5] = {3u, VK_ATTACHMENT_UNUSED, 0u, 1u, 2u};
  VkRenderingAttachmentLocationInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_LOCATION_INFO;
  info.colorAttachmentCount = 4u;
  info.pColorAttachmentLocations = map;
  CHECK(bounds.attachment_locations(info));
  map[0] = 4u;
  CHECK(!bounds.attachment_locations(info));
  map[0] = 0u;
  info.colorAttachmentCount = 5u;
  CHECK(!bounds.attachment_locations(info));
  info.pColorAttachmentLocations = nullptr;
  CHECK(!bounds.attachment_locations(info));
  info.colorAttachmentCount = 4u;
  CHECK(bounds.attachment_locations(info)); }

TEST(pipeline_state_bounds, input_attachment_indices_cover_no_more_colour_attachments_than_the_device_has)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 32u, 32u, 4u).properties);
  VkRenderingInputAttachmentIndexInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INPUT_ATTACHMENT_INDEX_INFO;
  info.colorAttachmentCount = 4u;
  CHECK(bounds.input_indices(info));
  info.colorAttachmentCount = 5u;
  CHECK(!bounds.input_indices(info)); }

TEST(pipeline_state_bounds, a_rendering_names_no_more_colour_attachments_than_the_device_has)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 32u, 32u, 8u).properties);
  VkRenderingAttachmentInfo colors[9] = {};
  VkRenderingInfo rendering = {};
  rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  rendering.colorAttachmentCount = 8u;
  rendering.pColorAttachments = colors;
  CHECK(bounds.rendering(rendering));
  rendering.colorAttachmentCount = 9u;
  CHECK(!bounds.rendering(rendering));
  rendering.colorAttachmentCount = 64u;
  CHECK(!bounds.rendering(rendering));
  rendering.colorAttachmentCount = 1u;
  rendering.pColorAttachments = nullptr;
  CHECK(!bounds.rendering(rendering));
  rendering.colorAttachmentCount = 0u;
  CHECK(bounds.rendering(rendering)); }

TEST(pipeline_state_bounds, a_colour_clear_names_an_attachment_inside_the_device_colour_attachments)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 32u, 32u, 8u).properties);
  VkClearAttachment clears[2] = {};
  clears[0].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  clears[0].colorAttachment = 7u;
  clears[1].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
  clears[1].colorAttachment = 0x40000000u;
  CHECK(bounds.clears(clears, 2u));
  clears[0].colorAttachment = VK_ATTACHMENT_UNUSED;
  CHECK(bounds.clears(clears, 2u));
  clears[0].colorAttachment = 8u;
  CHECK(!bounds.clears(clears, 2u));
  clears[0].colorAttachment = 0x40000000u;
  CHECK(!bounds.clears(clears, 1u));
  CHECK(!bounds.clears(nullptr, 1u));
  CHECK(bounds.clears(nullptr, 0u)); }

TEST(pipeline_state_bounds, a_render_pass_names_only_its_own_attachments_and_subpasses)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 32u, 32u, 8u).properties);
  VkAttachmentReference refs[9] = {};
  for (std::uint32_t at = 0u; at < 9u; at++) refs[at].attachment = at % 2u;
  VkSubpassDescription subpass = {};
  subpass.colorAttachmentCount = 8u;
  subpass.pColorAttachments = refs;
  VkSubpassDependency dependency = {};
  dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
  dependency.dstSubpass = 0u;
  VkRenderPassCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  create.attachmentCount = 2u;
  create.subpassCount = 1u;
  create.pSubpasses = &subpass;
  create.dependencyCount = 1u;
  create.pDependencies = &dependency;
  CHECK(bounds.render_pass(create));
  subpass.colorAttachmentCount = 9u;
  CHECK(!bounds.render_pass(create));
  subpass.colorAttachmentCount = 8u;
  refs[3].attachment = 2u;
  CHECK(!bounds.render_pass(create));
  refs[3].attachment = VK_ATTACHMENT_UNUSED;
  CHECK(bounds.render_pass(create));
  dependency.dstSubpass = 1u;
  CHECK(!bounds.render_pass(create));
  dependency.dstSubpass = 0u;
  const std::uint32_t preserved[1] = {2u};
  subpass.preserveAttachmentCount = 1u;
  subpass.pPreserveAttachments = preserved;
  CHECK(!bounds.render_pass(create));
  subpass.preserveAttachmentCount = 0u;
  VkInputAttachmentAspectReference aspect = {1u, 0u, VK_IMAGE_ASPECT_COLOR_BIT};
  VkRenderPassInputAttachmentAspectCreateInfo aspects = {};
  aspects.sType = VK_STRUCTURE_TYPE_RENDER_PASS_INPUT_ATTACHMENT_ASPECT_CREATE_INFO;
  aspects.aspectReferenceCount = 1u;
  aspects.pAspectReferences = &aspect;
  create.pNext = &aspects;
  CHECK(!bounds.render_pass(create));
  aspect.subpass = 0u;
  CHECK(!bounds.render_pass(create));
  subpass.inputAttachmentCount = 1u;
  subpass.pInputAttachments = refs;
  CHECK(bounds.render_pass(create));
  create.pSubpasses = nullptr;
  CHECK(!bounds.render_pass(create)); }

TEST(pipeline_state_bounds, a_render_pass2_bounds_its_colour_and_depth_resolve_attachments)
{ PipelineStateBounds bounds;
  bounds.learn(Learnt(16u, 32u, 32u, 4u).properties);
  VkAttachmentReference2 refs[5] = {};
  for (VkAttachmentReference2 &named : refs) named.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
  VkAttachmentReference2 depth = {};
  depth.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
  depth.attachment = 1u;
  VkSubpassDescriptionDepthStencilResolve resolve = {};
  resolve.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE;
  resolve.pDepthStencilResolveAttachment = &depth;
  VkSubpassDescription2 subpass = {};
  subpass.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2;
  subpass.pNext = &resolve;
  subpass.colorAttachmentCount = 4u;
  subpass.pColorAttachments = refs;
  VkRenderPassCreateInfo2 create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2;
  create.attachmentCount = 2u;
  create.subpassCount = 1u;
  create.pSubpasses = &subpass;
  CHECK(bounds.render_pass(create));
  subpass.colorAttachmentCount = 5u;
  CHECK(!bounds.render_pass(create));
  subpass.colorAttachmentCount = 4u;
  depth.attachment = 2u;
  CHECK(!bounds.render_pass(create));
  depth.attachment = VK_ATTACHMENT_UNUSED;
  CHECK(bounds.render_pass(create));
  subpass.pColorAttachments = nullptr;
  CHECK(!bounds.render_pass(create)); }
