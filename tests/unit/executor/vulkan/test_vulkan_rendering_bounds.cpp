#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

namespace {

struct RenderingDriver {
    std::uint32_t renderings = 0u;
    std::uint32_t clears = 0u;
    std::uint32_t passes = 0u;
    std::uint32_t framebuffers = 0u;
    std::uint32_t begins = 0u;
    std::uint32_t pipelines = 0u;
};

RenderingDriver rendering;

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{
    properties->properties = {};
    properties->properties.limits.maxColorAttachments = 8u;
    for (auto *link = static_cast<VkBaseOutStructure *>(properties->pNext); link != nullptr; link = link->pNext) {
        if (link->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT) continue;
        auto *const locations = reinterpret_cast<VkPhysicalDeviceSampleLocationsPropertiesEXT *>(link);
        locations->sampleLocationSampleCounts = VK_SAMPLE_COUNT_4_BIT;
        locations->maxSampleLocationGridSize = {1u, 1u};
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(VkDevice, const VkFramebufferCreateInfo *,
                                                   const VkAllocationCallbacks *, VkFramebuffer *framebuffer)
{
    rendering.framebuffers++;
    *framebuffer = reinterpret_cast<VkFramebuffer>(std::uintptr_t{0x9300} + rendering.framebuffers);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginRenderPass(VkCommandBuffer, const VkRenderPassBeginInfo *, VkSubpassContents)
{
    rendering.begins++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginRenderPass2(VkCommandBuffer, const VkRenderPassBeginInfo *, const VkSubpassBeginInfo *)
{
    rendering.begins++;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                         const VkGraphicsPipelineCreateInfo *,
                                                         const VkAllocationCallbacks *, VkPipeline *pipelines)
{
    for (uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(std::uintptr_t{0x9400} + at);
    rendering.pipelines += count;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo *)
{
    rendering.renderings++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdClearAttachments(VkCommandBuffer, uint32_t, const VkClearAttachment *, uint32_t,
                                                 const VkClearRect *)
{
    rendering.clears++;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass(VkDevice, const VkRenderPassCreateInfo *, const VkAllocationCallbacks *,
                                                  VkRenderPass *pass)
{
    rendering.passes++;
    *pass = reinterpret_cast<VkRenderPass>(std::uintptr_t{0x9100});
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass2(VkDevice, const VkRenderPassCreateInfo2 *,
                                                   const VkAllocationCallbacks *, VkRenderPass *pass)
{
    rendering.passes++;
    *pass = reinterpret_cast<VkRenderPass>(std::uintptr_t{0x9200});
    return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{
    if (std::strcmp(name, "vkCmdBeginRenderingKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&vkCmdBeginRendering);
    if (std::strcmp(name, "vkCreateRenderPass2KHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&vkCreateRenderPass2);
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
        rendering = RenderingDriver{};
        recorder = reinterpret_cast<VkCommandBuffer>(static_cast<std::uintptr_t>(command_buffer(pool(0u))));
    }

    VkDevice host() const { return reinterpret_cast<VkDevice>(static_cast<std::uintptr_t>(device)); }

    void begin(std::uint32_t colors)
    {
        const VkRenderingAttachmentInfo attachments[64] = {};
        VkRenderingInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        info.colorAttachmentCount = colors;
        info.pColorAttachments = attachments;
        backend().on_vkCmdBeginRendering(recorder, &info);
        backend().on_vkCmdBeginRenderingKHR(recorder, &info);
    }

    void clear(std::uint32_t attachment)
    {
        VkClearAttachment named = {};
        named.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        named.colorAttachment = attachment;
        const VkClearRect rect = {};
        backend().on_vkCmdClearAttachments(recorder, 1u, &named, 1u, &rect);
    }

    VkCommandBuffer recorder = VK_NULL_HANDLE;
};

VkResult pass_with(Rig &rig, std::uint32_t colors, VkRenderPass &made)
{ VkAttachmentReference refs[16] = {};
  VkSubpassDescription subpass = {};
  subpass.colorAttachmentCount = colors;
  subpass.pColorAttachments = refs;
  const VkAttachmentDescription attachment = {};
  VkRenderPassCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  create.attachmentCount = 1u;
  create.pAttachments = &attachment;
  create.subpassCount = 1u;
  create.pSubpasses = &subpass;
  made = VK_NULL_HANDLE;
  return rig.backend().on_vkCreateRenderPass(rig.host(), &create, nullptr, &made); }

VkResult pass2_with(Rig &rig, std::uint32_t attachment, bool khr, VkRenderPass &made)
{ VkAttachmentReference2 ref = {};
  ref.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
  ref.attachment = attachment;
  VkSubpassDescription2 subpass = {};
  subpass.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2;
  subpass.colorAttachmentCount = 1u;
  subpass.pColorAttachments = &ref;
  VkAttachmentDescription2 described = {};
  described.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
  VkRenderPassCreateInfo2 create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2;
  create.attachmentCount = 1u;
  create.pAttachments = &described;
  create.subpassCount = 1u;
  create.pSubpasses = &subpass;
  made = VK_NULL_HANDLE;
  if (khr) return rig.backend().on_vkCreateRenderPass2KHR(rig.host(), &create, nullptr, &made);
  return rig.backend().on_vkCreateRenderPass2(rig.host(), &create, nullptr, &made); }

}

TEST(vulkan_rendering_bounds, a_rendering_with_the_device_colour_attachments_reaches_the_driver)
{ Rig rig;
  rig.begin(8u);
  rig.begin(0u);
  CHECK_EQ(rendering.renderings, 4u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_rendering_bounds, a_rendering_with_more_colour_attachments_than_the_device_has_never_reaches_the_driver)
{ Rig rig;
  rig.begin(64u);
  CHECK_EQ(rendering.renderings, 0u);
  CHECK(rig.backend().lost());
  Rig one_past;
  one_past.begin(9u);
  CHECK_EQ(rendering.renderings, 0u);
  CHECK(one_past.backend().lost()); }

TEST(vulkan_rendering_bounds, a_colour_clear_past_the_device_colour_attachments_never_reaches_the_driver)
{ Rig rig;
  rig.clear(7u);
  rig.clear(VK_ATTACHMENT_UNUSED);
  CHECK_EQ(rendering.clears, 2u);
  CHECK(!rig.backend().lost());
  rig.clear(0x40000000u);
  CHECK_EQ(rendering.clears, 2u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_rendering_bounds, a_render_pass_with_too_many_colours_or_a_foreign_attachment_is_refused_before_the_driver)
{ Rig rig;
  VkRenderPass made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(pass_with(rig, 8u, made)), static_cast<int>(VK_SUCCESS));
  CHECK(made != VK_NULL_HANDLE);
  CHECK_EQ(static_cast<int>(pass_with(rig, 9u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK(made == VK_NULL_HANDLE);
  CHECK_EQ(static_cast<int>(pass2_with(rig, 0u, false, made)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(static_cast<int>(pass2_with(rig, 0u, true, made)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(static_cast<int>(pass2_with(rig, 1u, false, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(static_cast<int>(pass2_with(rig, 0x40000000u, true, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK(made == VK_NULL_HANDLE);
  CHECK_EQ(rendering.passes, 3u);
  CHECK(rig.sink().holding("a render pass names attachments or subpasses it does not have")); }

namespace {

// The trigger: four attachments that all clear, one subpass.
VkRenderPass cleared_pass(Rig &rig)
{ VkAttachmentDescription four[4] = {};
  for (VkAttachmentDescription &attachment : four) {
      attachment.format = VK_FORMAT_R8G8B8A8_UNORM;
      attachment.samples = VK_SAMPLE_COUNT_1_BIT;
      attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  }
  const VkSubpassDescription subpass = {};
  VkRenderPassCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  create.attachmentCount = 4u;
  create.pAttachments = four;
  create.subpassCount = 1u;
  create.pSubpasses = &subpass;
  VkRenderPass made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateRenderPass(rig.host(), &create, nullptr, &made)),
           static_cast<int>(VK_SUCCESS));
  return made; }

VkFramebuffer framebuffer_for(Rig &rig, VkRenderPass pass, std::uint32_t views, VkResult expected)
{ const VkImageView named[4] = {reinterpret_cast<VkImageView>(std::uintptr_t{0xA10}),
                                reinterpret_cast<VkImageView>(std::uintptr_t{0xA20}),
                                reinterpret_cast<VkImageView>(std::uintptr_t{0xA30}),
                                reinterpret_cast<VkImageView>(std::uintptr_t{0xA40})};
  VkFramebufferCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  create.renderPass = pass;
  create.attachmentCount = views;
  create.pAttachments = named;
  create.width = 64u;
  create.height = 64u;
  create.layers = 1u;
  VkFramebuffer made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateFramebuffer(rig.host(), &create, nullptr, &made)),
           static_cast<int>(expected));
  return made; }

void begin_pass(Rig &rig, VkRenderPass pass, VkFramebuffer framebuffer, std::uint32_t clears, const void *next = nullptr)
{ const VkClearValue values[4] = {};
  VkRenderPassBeginInfo begin = {};
  begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  begin.pNext = next;
  begin.renderPass = pass;
  begin.framebuffer = framebuffer;
  begin.clearValueCount = clears;
  begin.pClearValues = values;
  rig.backend().on_vkCmdBeginRenderPass(rig.recorder, &begin, VK_SUBPASS_CONTENTS_INLINE); }

VkResult pipeline_in(Rig &rig, VkRenderPass pass, std::uint32_t subpass)
{ VkGraphicsPipelineCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  create.renderPass = pass;
  create.subpass = subpass;
  VkPipeline made = VK_NULL_HANDLE;
  return rig.backend().on_vkCreateGraphicsPipelines(rig.host(), VK_NULL_HANDLE, 1u, &create, nullptr, &made); }

}

TEST(vulkan_rendering_bounds, a_framebuffer_with_fewer_attachments_than_its_render_pass_never_reaches_the_driver)
{ Rig rig;
  const VkRenderPass pass = cleared_pass(rig);
  CHECK(framebuffer_for(rig, pass, 1u, VK_ERROR_INITIALIZATION_FAILED) == VK_NULL_HANDLE);
  CHECK(framebuffer_for(rig, pass, 3u, VK_ERROR_INITIALIZATION_FAILED) == VK_NULL_HANDLE);
  CHECK_EQ(rendering.framebuffers, 0u);
  CHECK(rig.sink().holding("a framebuffer holds another number of attachments than its render pass"));
  CHECK(framebuffer_for(rig, pass, 4u, VK_SUCCESS) != VK_NULL_HANDLE);
  CHECK_EQ(rendering.framebuffers, 1u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_rendering_bounds, a_begin_with_a_framebuffer_of_another_render_pass_s_attachment_count_never_reaches_the_driver)
{ Rig rig;
  const VkRenderPass cleared = cleared_pass(rig);
  VkRenderPass narrow = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(pass2_with(rig, 0u, false, narrow)), static_cast<int>(VK_SUCCESS));
  const VkFramebuffer one = framebuffer_for(rig, narrow, 1u, VK_SUCCESS);
  begin_pass(rig, cleared, one, 4u);
  CHECK_EQ(rendering.begins, 0u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("a render pass begin names a framebuffer of another attachment count")); }

TEST(vulkan_rendering_bounds, a_begin_with_too_few_clear_values_never_reaches_the_driver)
{ Rig rig;
  const VkRenderPass pass = cleared_pass(rig);
  const VkFramebuffer four = framebuffer_for(rig, pass, 4u, VK_SUCCESS);
  begin_pass(rig, pass, four, 4u);
  CHECK_EQ(rendering.begins, 1u);
  CHECK(!rig.backend().lost());
  Rig short_of;
  const VkRenderPass again = cleared_pass(short_of);
  begin_pass(short_of, again, framebuffer_for(short_of, again, 4u, VK_SUCCESS), 0u);
  CHECK_EQ(rendering.begins, 0u);
  CHECK(short_of.backend().lost());
  Rig three;
  const VkRenderPass third = cleared_pass(three);
  VkSubpassBeginInfo contents = {};
  contents.sType = VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO;
  const VkClearValue values[3] = {};
  VkRenderPassBeginInfo begin = {};
  begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  begin.renderPass = third;
  begin.framebuffer = framebuffer_for(three, third, 4u, VK_SUCCESS);
  begin.clearValueCount = 3u;
  begin.pClearValues = values;
  three.backend().on_vkCmdBeginRenderPass2KHR(three.recorder, &begin, &contents);
  CHECK_EQ(rendering.begins, 0u);
  CHECK(three.backend().lost()); }

TEST(vulkan_rendering_bounds, begin_sample_locations_past_the_device_s_grid_never_reach_the_driver)
{ Rig rig;
  const VkRenderPass pass = cleared_pass(rig);
  const VkFramebuffer four = framebuffer_for(rig, pass, 4u, VK_SUCCESS);
  VkSampleLocationEXT points[64] = {};
  VkAttachmentSampleLocationsEXT initial = {};
  initial.sampleLocationsInfo.sType = VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT;
  initial.sampleLocationsInfo.sampleLocationsPerPixel = VK_SAMPLE_COUNT_4_BIT;
  initial.sampleLocationsInfo.sampleLocationGridSize = {1u, 1u};
  initial.sampleLocationsInfo.sampleLocationsCount = 4u;
  initial.sampleLocationsInfo.pSampleLocations = points;
  VkRenderPassSampleLocationsBeginInfoEXT locations = {};
  locations.sType = VK_STRUCTURE_TYPE_RENDER_PASS_SAMPLE_LOCATIONS_BEGIN_INFO_EXT;
  locations.attachmentInitialSampleLocationsCount = 1u;
  locations.pAttachmentInitialSampleLocations = &initial;
  begin_pass(rig, pass, four, 4u, &locations);
  CHECK_EQ(rendering.begins, 1u);
  CHECK(!rig.backend().lost());
  initial.sampleLocationsInfo.sampleLocationGridSize = {4u, 4u};
  initial.sampleLocationsInfo.sampleLocationsCount = 64u;
  begin_pass(rig, pass, four, 4u, &locations);
  CHECK_EQ(rendering.begins, 1u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("a render pass begin's sample locations exceed the device's sample location grid")); }

TEST(vulkan_rendering_bounds, a_graphics_pipeline_naming_a_subpass_its_render_pass_lacks_never_reaches_the_driver)
{ Rig rig;
  const VkRenderPass pass = cleared_pass(rig);
  CHECK_EQ(static_cast<int>(pipeline_in(rig, pass, 1000u)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(static_cast<int>(pipeline_in(rig, pass, 1u)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(static_cast<int>(pipeline_in(rig, reinterpret_cast<VkRenderPass>(std::uintptr_t{0xBAD0}), 0u)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(rendering.pipelines, 0u);
  CHECK(rig.sink().holding("a graphics pipeline names a subpass its render pass does not have"));
  CHECK_EQ(static_cast<int>(pipeline_in(rig, pass, 0u)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(static_cast<int>(pipeline_in(rig, VK_NULL_HANDLE, 7u)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(rendering.pipelines, 2u); }
