#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

namespace {

struct RangesDriver {
    std::uint32_t uploads = 0u;
    std::uint32_t copies2 = 0u;
    std::uint32_t dispatches = 0u;
    std::uint32_t queries_ended = 0u;
    std::uint32_t passes_ended = 0u;
    std::uint32_t copies = 0u;
    std::uint32_t indirect_draws = 0u;
    std::uint32_t queries_begun = 0u;
    std::uint32_t subpasses = 0u;
    std::uint32_t views_made = 0u;
    std::uint32_t timestamps = 0u;
};

RangesDriver driven;

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
constexpr std::uint64_t recorder = 0x9100u;

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{
    properties->properties = {};
    properties->properties.limits.maxColorAttachments = 8u;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice, const VkBufferCreateInfo *, const VkAllocationCallbacks *,
                                              VkBuffer *buffer)
{
    *buffer = reinterpret_cast<VkBuffer>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice, VkBuffer, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo *, const VkAllocationCallbacks *,
                                             VkImage *image)
{
    *image = reinterpret_cast<VkImage>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice, const VkImageViewCreateInfo *, const VkAllocationCallbacks *,
                                                 VkImageView *view)
{
    driven.views_made++;
    *view = reinterpret_cast<VkImageView>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateQueryPool(VkDevice, const VkQueryPoolCreateInfo *, const VkAllocationCallbacks *,
                                                 VkQueryPool *pool)
{
    *pool = reinterpret_cast<VkQueryPool>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(VkDevice, VkQueryPool, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass2(VkDevice, const VkRenderPassCreateInfo2 *,
                                                   const VkAllocationCallbacks *, VkRenderPass *pass)
{
    *pass = reinterpret_cast<VkRenderPass>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyRenderPass(VkDevice, VkRenderPass, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(VkDevice, const VkFramebufferCreateInfo *, const VkAllocationCallbacks *,
                                                   VkFramebuffer *framebuffer)
{
    *framebuffer = reinterpret_cast<VkFramebuffer>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyFramebuffer(VkDevice, VkFramebuffer, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                         const VkGraphicsPipelineCreateInfo *,
                                                         const VkAllocationCallbacks *, VkPipeline *pipelines)
{
    for (uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateComputePipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                        const VkComputePipelineCreateInfo *,
                                                        const VkAllocationCallbacks *, VkPipeline *pipelines)
{
    for (uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) {}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer, VkBuffer, VkImage, VkImageLayout, uint32_t,
                                                  const VkBufferImageCopy *)
{
    driven.uploads++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyBuffer(VkCommandBuffer, VkBuffer, VkBuffer, uint32_t, const VkBufferCopy *)
{
    driven.copies++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndirect(VkCommandBuffer, VkBuffer, VkDeviceSize, uint32_t, uint32_t)
{
    driven.indirect_draws++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginQuery(VkCommandBuffer, VkQueryPool, uint32_t, VkQueryControlFlags)
{
    driven.queries_begun++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdWriteTimestamp(VkCommandBuffer, VkPipelineStageFlagBits, VkQueryPool, uint32_t)
{
    driven.timestamps++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginRenderPass2(VkCommandBuffer, const VkRenderPassBeginInfo *,
                                                 const VkSubpassBeginInfo *)
{
    driven.subpasses++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdNextSubpass2(VkCommandBuffer, const VkSubpassBeginInfo *, const VkSubpassEndInfo *)
{
    driven.subpasses++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdEndRenderPass2(VkCommandBuffer, const VkSubpassEndInfo *)
{
    driven.passes_ended++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdEndRenderPass(VkCommandBuffer)
{
    driven.passes_ended++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo *) {}

VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer)
{
    driven.passes_ended++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdNextSubpass(VkCommandBuffer, VkSubpassContents)
{
    driven.subpasses++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdEndQuery(VkCommandBuffer, VkQueryPool, uint32_t)
{
    driven.queries_ended++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdDispatchIndirect(VkCommandBuffer, VkBuffer, VkDeviceSize)
{
    driven.dispatches++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyBuffer2(VkCommandBuffer, const VkCopyBufferInfo2 *)
{
    driven.copies2++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImage2(VkCommandBuffer, const VkCopyImageInfo2 *)
{
    driven.copies2++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage2(VkCommandBuffer, const VkBlitImageInfo2 *)
{
    driven.copies2++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdResolveImage2(VkCommandBuffer, const VkResolveImageInfo2 *)
{
    driven.copies2++;
}

}

namespace {

struct Rig : av::VulkanWireRig {
    Rig()
    {
        av::fake_vulkan = av::FakeVulkanDriver{};
        av::fake_vulkan.families = 1u;
        av::fake_vulkan.family_flags[0] = universal;
        driven = RangesDriver{};
    }

    VkDevice host() const { return reinterpret_cast<VkDevice>(device); }
    VkCommandBuffer recording() const { return reinterpret_cast<VkCommandBuffer>(recorder); }

    // An indirect draw or dispatch reaches the driver only with a pipeline of its kind bound.
    void bind_made(VkPipelineBindPoint point)
    {
        VkPipelineShaderStageCreateInfo stage = {};
        stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.module = reinterpret_cast<VkShaderModule>(std::uintptr_t{0x77});
        stage.pName = "main";
        VkPipeline pipeline = VK_NULL_HANDLE;
        if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) {
            stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
            VkGraphicsPipelineCreateInfo create = {};
            create.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            create.stageCount = 1u;
            create.pStages = &stage;
            CHECK_EQ(static_cast<int>(backend().on_vkCreateGraphicsPipelines(host(), VK_NULL_HANDLE, 1u, &create, nullptr,
                                                                              &pipeline)),
                     static_cast<int>(VK_SUCCESS));
        } else {
            stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            VkComputePipelineCreateInfo create = {};
            create.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
            create.stage = stage;
            CHECK_EQ(static_cast<int>(backend().on_vkCreateComputePipelines(host(), VK_NULL_HANDLE, 1u, &create, nullptr,
                                                                             &pipeline)),
                     static_cast<int>(VK_SUCCESS));
        }
        backend().on_vkCmdBindPipeline(recording(), point, pipeline);
    }

    VkBuffer buffer_of(VkDeviceSize size)
    {
        VkBufferCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        create.size = size;
        create.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
        VkBuffer made = VK_NULL_HANDLE;
        CHECK_EQ(static_cast<int>(backend().on_vkCreateBuffer(host(), &create, nullptr, &made)), static_cast<int>(VK_SUCCESS));
        return made;
    }

    VkImage picture(VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT)
    {
        VkImageCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        create.imageType = VK_IMAGE_TYPE_2D;
        create.format = VK_FORMAT_R8G8B8A8_UNORM;
        create.extent = {64u, 64u, 1u};
        create.mipLevels = 1u;
        create.arrayLayers = 1u;
        create.samples = samples;
        create.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VkImage made = VK_NULL_HANDLE;
        CHECK_EQ(static_cast<int>(backend().on_vkCreateImage(host(), &create, nullptr, &made)), static_cast<int>(VK_SUCCESS));
        return made;
    }

    VkQueryPool pool_of(VkQueryType type, std::uint32_t queries)
    {
        VkQueryPoolCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        create.queryType = type;
        create.queryCount = queries;
        VkQueryPool made = VK_NULL_HANDLE;
        CHECK_EQ(static_cast<int>(backend().on_vkCreateQueryPool(host(), &create, nullptr, &made)),
                 static_cast<int>(VK_SUCCESS));
        return made;
    }

    VkRenderPass pass_of(const std::uint32_t *masks, std::uint32_t count)
    {
        VkSubpassDescription2 subpasses[2] = {};
        for (std::uint32_t at = 0u; at < count; at++) {
            subpasses[at].sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2;
            subpasses[at].viewMask = masks[at];
        }
        VkRenderPassCreateInfo2 create = {};
        create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2;
        create.subpassCount = count;
        create.pSubpasses = subpasses;
        VkRenderPass made = VK_NULL_HANDLE;
        CHECK_EQ(static_cast<int>(backend().on_vkCreateRenderPass2(host(), &create, nullptr, &made)),
                 static_cast<int>(VK_SUCCESS));
        return made;
    }

    void begin_pass(VkRenderPass pass)
    {
        VkFramebufferCreateInfo frame = {};
        frame.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        frame.renderPass = pass;
        frame.width = 64u;
        frame.height = 64u;
        frame.layers = 1u;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        CHECK_EQ(static_cast<int>(backend().on_vkCreateFramebuffer(host(), &frame, nullptr, &framebuffer)),
                 static_cast<int>(VK_SUCCESS));
        VkRenderPassBeginInfo begin = {};
        begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = pass;
        begin.framebuffer = framebuffer;
        VkSubpassBeginInfo contents = {};
        contents.sType = VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO;
        backend().on_vkCmdBeginRenderPass2(recording(), &begin, &contents);
    }

    void next_subpass()
    {
        VkSubpassBeginInfo contents = {};
        contents.sType = VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO;
        VkSubpassEndInfo ending = {};
        ending.sType = VK_STRUCTURE_TYPE_SUBPASS_END_INFO;
        backend().on_vkCmdNextSubpass2(recording(), &contents, &ending);
    }
};

}

namespace {

constexpr VkImageSubresourceLayers colour = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};

VkImageCopy2 whole_copy()
{ return VkImageCopy2{VK_STRUCTURE_TYPE_IMAGE_COPY_2, nullptr, colour, {0, 0, 0}, colour, {0, 0, 0}, {64u, 64u, 1u}}; }

VkImageBlit2 halving_blit()
{ return VkImageBlit2{VK_STRUCTURE_TYPE_IMAGE_BLIT_2, nullptr, colour, {{0, 0, 0}, {64, 64, 1}}, colour,
                      {{0, 0, 0}, {32, 32, 1}}}; }

VkImageResolve2 whole_resolve()
{ return VkImageResolve2{VK_STRUCTURE_TYPE_IMAGE_RESOLVE_2, nullptr, colour, {0, 0, 0}, colour, {0, 0, 0},
                         {64u, 64u, 1u}}; }

VkDependencyInfo one_image(const VkImageMemoryBarrier2 &barrier)
{ VkDependencyInfo dependency = {};
  dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  dependency.imageMemoryBarrierCount = 1u;
  dependency.pImageMemoryBarriers = &barrier;
  return dependency; }

}

TEST(vulkan_recorded_ranges, a_fill_from_past_the_end_of_an_ordinary_buffer_never_reaches_the_driver)
{ Rig rig;
  const VkBuffer buffer = rig.buffer_of(4096u);
  rig.backend().on_vkCmdFillBuffer(rig.recording(), buffer, 0u, VK_WHOLE_SIZE, 0u);
  CHECK_EQ(av::fake_vulkan.fills, 1u);
  CHECK(!rig.backend().lost());
  rig.backend().on_vkCmdFillBuffer(rig.recording(), buffer, 8192u, VK_WHOLE_SIZE, 0u);
  CHECK_EQ(av::fake_vulkan.fills, 1u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_recorded_ranges, a_copy_or_indirect_draw_past_its_buffer_never_reaches_the_driver)
{ Rig rig;
  const VkBuffer small = rig.buffer_of(4096u);
  const VkBuffer large = rig.buffer_of(std::uint64_t{1} << 30);
  const VkBufferCopy giant = {0u, 0u, std::uint64_t{1} << 30};
  rig.backend().on_vkCmdCopyBuffer(rig.recording(), small, large, 1u, &giant);
  CHECK_EQ(driven.copies, 0u);
  CHECK(rig.backend().lost());
  Rig draws;
  const VkBuffer arguments = draws.buffer_of(4096u);
  draws.bind_made(VK_PIPELINE_BIND_POINT_GRAPHICS);
  draws.backend().on_vkCmdDrawIndirect(draws.recording(), arguments, 4096u - 16u, 1u, 0u);
  CHECK_EQ(driven.indirect_draws, 1u);
  draws.backend().on_vkCmdDrawIndirect(draws.recording(), arguments, std::uint64_t{1} << 40, 1u, 0u);
  CHECK_EQ(driven.indirect_draws, 1u);
  CHECK(draws.backend().lost()); }

TEST(vulkan_recorded_ranges, a_destroyed_buffer_s_size_is_forgotten)
{ Rig rig;
  const VkBuffer buffer = rig.buffer_of(4096u);
  rig.backend().ended(reinterpret_cast<std::uint64_t>(buffer));
  rig.backend().on_vkCmdFillBuffer(rig.recording(), buffer, 0u, 4u, 0u);
  CHECK_EQ(av::fake_vulkan.fills, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_recorded_ranges, a_copy_into_a_mip_level_the_image_does_not_have_never_reaches_the_driver)
{ Rig rig;
  const VkBuffer buffer = rig.buffer_of(1u << 20);
  const VkImage image = rig.picture();
  VkBufferImageCopy region = {};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
  region.imageExtent = {64u, 64u, 1u};
  rig.backend().on_vkCmdCopyBufferToImage(rig.recording(), buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u,
                                          &region);
  CHECK_EQ(driven.uploads, 1u);
  region.imageSubresource.mipLevel = 1000u;
  rig.backend().on_vkCmdCopyBufferToImage(rig.recording(), buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u,
                                          &region);
  CHECK_EQ(driven.uploads, 1u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_recorded_ranges, a_view_of_a_level_past_its_image_is_refused_before_the_driver_makes_it)
{ Rig rig;
  VkImageViewCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  create.image = rig.picture();
  create.viewType = VK_IMAGE_VIEW_TYPE_2D;
  create.format = VK_FORMAT_R8G8B8A8_UNORM;
  create.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 200u, 1u, 0u, 1u};
  VkImageView view = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateImageView(rig.host(), &create, nullptr, &view)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(driven.views_made, 0u);
  create.subresourceRange.baseMipLevel = 0u;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateImageView(rig.host(), &create, nullptr, &view)),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driven.views_made, 1u); }

TEST(vulkan_recorded_ranges, a_query_reset_or_timestamp_past_its_pool_never_reaches_the_driver)
{ Rig rig;
  const VkQueryPool occlusion = rig.pool_of(VK_QUERY_TYPE_OCCLUSION, 1u);
  rig.backend().on_vkCmdResetQueryPool(rig.recording(), occlusion, 0u, 1u);
  CHECK_EQ(av::fake_vulkan.query_resets, 1u);
  rig.backend().on_vkCmdResetQueryPool(rig.recording(), occlusion, 0u, 0x10000000u);
  CHECK_EQ(av::fake_vulkan.query_resets, 1u);
  CHECK(rig.backend().lost());
  Rig stamped;
  const VkQueryPool stamps = stamped.pool_of(VK_QUERY_TYPE_TIMESTAMP, 4u);
  stamped.backend().on_vkCmdWriteTimestamp(stamped.recording(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, stamps, 3u);
  CHECK_EQ(driven.timestamps, 1u);
  stamped.backend().on_vkCmdWriteTimestamp(stamped.recording(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, stamps,
                                           0x00FFFFFFu);
  CHECK_EQ(driven.timestamps, 1u);
  CHECK(stamped.backend().lost()); }

TEST(vulkan_recorded_ranges, a_query_in_a_multiview_subpass_needs_a_slot_for_each_view)
{ Rig rig;
  const std::uint32_t masks[2] = {0x3u, 0x1u};
  const VkRenderPass pass = rig.pass_of(masks, 2u);
  const VkQueryPool pool = rig.pool_of(VK_QUERY_TYPE_OCCLUSION, 2u);
  rig.begin_pass(pass);
  rig.backend().on_vkCmdBeginQuery(rig.recording(), pool, 0u, 0u);
  CHECK_EQ(driven.queries_begun, 1u);
  rig.next_subpass();
  rig.backend().on_vkCmdBeginQuery(rig.recording(), pool, 1u, 0u);
  CHECK_EQ(driven.queries_begun, 2u);
  CHECK(!rig.backend().lost());
  Rig first;
  const VkRenderPass viewed = first.pass_of(masks, 2u);
  const VkQueryPool slots = first.pool_of(VK_QUERY_TYPE_OCCLUSION, 2u);
  first.begin_pass(viewed);
  first.backend().on_vkCmdBeginQuery(first.recording(), slots, 1u, 0u);
  CHECK_EQ(driven.queries_begun, 0u);
  CHECK(first.backend().lost()); }

TEST(vulkan_recorded_ranges, a_subpass_past_the_last_of_its_render_pass_is_never_begun)
{ Rig rig;
  const std::uint32_t masks[1] = {0u};
  rig.begin_pass(rig.pass_of(masks, 1u));
  CHECK_EQ(driven.subpasses, 1u);
  rig.next_subpass();
  CHECK_EQ(driven.subpasses, 1u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_recorded_ranges, the_copy_blit_and_resolve_infos_reach_the_driver_only_inside_their_buffers_and_images)
{ Rig rig;
  const VkBuffer buffer = rig.buffer_of(4096u);
  const VkImage  source = rig.picture();
  const VkImage  target = rig.picture();
  const VkImage  sampled = rig.picture(VK_SAMPLE_COUNT_4_BIT);
  const VkBufferCopy2 bytes = {VK_STRUCTURE_TYPE_BUFFER_COPY_2, nullptr, 0u, 0u, 4096u};
  const VkCopyBufferInfo2 buffers = {VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2, nullptr, buffer, buffer, 1u, &bytes};
  const VkImageCopy2 texels = whole_copy();
  const VkCopyImageInfo2 images = {VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2, nullptr, source, VK_IMAGE_LAYOUT_GENERAL,
                                   target, VK_IMAGE_LAYOUT_GENERAL, 1u, &texels};
  const VkImageBlit2 halved = halving_blit();
  const VkBlitImageInfo2 blit = {VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2, nullptr, source, VK_IMAGE_LAYOUT_GENERAL, target,
                                 VK_IMAGE_LAYOUT_GENERAL, 1u, &halved, VK_FILTER_LINEAR};
  const VkImageResolve2 resolved = whole_resolve();
  const VkResolveImageInfo2 resolve = {VK_STRUCTURE_TYPE_RESOLVE_IMAGE_INFO_2, nullptr, sampled, VK_IMAGE_LAYOUT_GENERAL,
                                       target, VK_IMAGE_LAYOUT_GENERAL, 1u, &resolved};
  rig.backend().on_vkCmdCopyBuffer2(rig.recording(), &buffers);
  rig.backend().on_vkCmdCopyBuffer2KHR(rig.recording(), &buffers);
  rig.backend().on_vkCmdCopyImage2(rig.recording(), &images);
  rig.backend().on_vkCmdCopyImage2KHR(rig.recording(), &images);
  rig.backend().on_vkCmdBlitImage2(rig.recording(), &blit);
  rig.backend().on_vkCmdBlitImage2KHR(rig.recording(), &blit);
  rig.backend().on_vkCmdResolveImage2(rig.recording(), &resolve);
  rig.backend().on_vkCmdResolveImage2KHR(rig.recording(), &resolve);
  CHECK_EQ(driven.copies2, 8u);
  CHECK(!rig.backend().lost());
  const VkBufferCopy2 past = {VK_STRUCTURE_TYPE_BUFFER_COPY_2, nullptr, 0u, 1u, 4096u};
  const VkCopyBufferInfo2 overrun = {VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2, nullptr, buffer, buffer, 1u, &past};
  rig.backend().on_vkCmdCopyBuffer2KHR(rig.recording(), &overrun);
  CHECK_EQ(driven.copies2, 8u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_recorded_ranges, an_image_copy_blit_or_resolve_past_its_images_never_reaches_the_driver)
{ { Rig rig;
    VkImageCopy2 deep = whole_copy();
    deep.srcSubresource.mipLevel = 1000u;
    const VkCopyImageInfo2 images = {VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2, nullptr, rig.picture(),
                                     VK_IMAGE_LAYOUT_GENERAL, rig.picture(), VK_IMAGE_LAYOUT_GENERAL, 1u, &deep};
    rig.backend().on_vkCmdCopyImage2KHR(rig.recording(), &images);
    CHECK_EQ(driven.copies2, 0u);
    CHECK(rig.backend().lost()); }
  { Rig rig;
    VkImageBlit2 wide = halving_blit();
    wide.dstOffsets[1].x = 65;
    const VkBlitImageInfo2 blit = {VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2, nullptr, rig.picture(), VK_IMAGE_LAYOUT_GENERAL,
                                   rig.picture(), VK_IMAGE_LAYOUT_GENERAL, 1u, &wide, VK_FILTER_LINEAR};
    rig.backend().on_vkCmdBlitImage2KHR(rig.recording(), &blit);
    CHECK_EQ(driven.copies2, 0u);
    CHECK(rig.backend().lost()); }
  { Rig rig;
    const VkImageResolve2 resolved = whole_resolve();
    const VkResolveImageInfo2 single = {VK_STRUCTURE_TYPE_RESOLVE_IMAGE_INFO_2, nullptr, rig.picture(),
                                        VK_IMAGE_LAYOUT_GENERAL, rig.picture(), VK_IMAGE_LAYOUT_GENERAL, 1u, &resolved};
    rig.backend().on_vkCmdResolveImage2KHR(rig.recording(), &single);
    CHECK_EQ(driven.copies2, 0u);
    CHECK(rig.backend().lost()); } }

TEST(vulkan_recorded_ranges, a_barrier_over_layers_its_image_does_not_have_never_reaches_the_driver)
{ Rig rig;
  VkImageMemoryBarrier2 barrier = {};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = rig.picture();
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, VK_REMAINING_MIP_LEVELS, 0u, VK_REMAINING_ARRAY_LAYERS};
  const VkDependencyInfo whole = one_image(barrier);
  const VkCommandBuffer  pooled = reinterpret_cast<VkCommandBuffer>(rig.command_buffer(rig.pool(0u)));
  rig.backend().on_vkCmdPipelineBarrier2(pooled, &whole);
  rig.backend().on_vkCmdPipelineBarrier2KHR(pooled, &whole);
  CHECK_EQ(av::fake_vulkan.barriers2_recorded, 2u);
  CHECK(!rig.backend().lost());
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 4096u, 1u};
  const VkDependencyInfo far = one_image(barrier);
  rig.backend().on_vkCmdPipelineBarrier2KHR(pooled, &far);
  CHECK_EQ(av::fake_vulkan.barriers2_recorded, 2u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_recorded_ranges, an_indirect_dispatch_reads_its_arguments_only_from_inside_its_buffer)
{ Rig rig;
  const VkBuffer arguments = rig.buffer_of(4096u);
  rig.bind_made(VK_PIPELINE_BIND_POINT_COMPUTE);
  rig.backend().on_vkCmdDispatchIndirect(rig.recording(), arguments, 4096u - sizeof(VkDispatchIndirectCommand));
  CHECK_EQ(driven.dispatches, 1u);
  rig.backend().on_vkCmdDispatchIndirect(rig.recording(), arguments, 4096u - 4u);
  CHECK_EQ(driven.dispatches, 1u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_recorded_ranges, a_query_ends_inside_its_pool_and_an_ended_pass_leaves_one_slot_per_query)
{ Rig rig;
  const std::uint32_t masks[2] = {0x3u, 0x3u};
  const VkQueryPool pool = rig.pool_of(VK_QUERY_TYPE_OCCLUSION, 2u);
  rig.begin_pass(rig.pass_of(masks, 2u));
  rig.backend().on_vkCmdNextSubpass(rig.recording(), VK_SUBPASS_CONTENTS_INLINE);
  CHECK_EQ(driven.subpasses, 2u);
  rig.backend().on_vkCmdEndQuery(rig.recording(), pool, 0u);
  CHECK_EQ(driven.queries_ended, 1u);
  rig.backend().on_vkCmdEndRenderPass(rig.recording());
  rig.backend().on_vkCmdEndQuery(rig.recording(), pool, 1u);
  CHECK_EQ(driven.queries_ended, 2u);
  rig.begin_pass(rig.pass_of(masks, 1u));
  rig.backend().on_vkCmdEndRenderPass2(rig.recording(), nullptr);
  rig.begin_pass(rig.pass_of(masks, 1u));
  rig.backend().on_vkCmdEndRenderPass2KHR(rig.recording(), nullptr);
  rig.backend().on_vkCmdEndQuery(rig.recording(), pool, 1u);
  CHECK_EQ(driven.queries_ended, 3u);
  CHECK_EQ(driven.passes_ended, 3u);
  CHECK(!rig.backend().lost());
  rig.begin_pass(rig.pass_of(masks, 1u));
  rig.backend().on_vkCmdEndQuery(rig.recording(), pool, 1u);
  CHECK_EQ(driven.queries_ended, 3u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_recorded_ranges, ending_dynamic_rendering_leaves_one_slot_per_query)
{ Rig rig;
  const VkQueryPool pool = rig.pool_of(VK_QUERY_TYPE_OCCLUSION, 2u);
  VkRenderingInfo rendering = {};
  rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  rendering.layerCount = 1u;
  rendering.viewMask = 0x3u;
  rig.backend().on_vkCmdBeginRendering(rig.recording(), &rendering);
  rig.backend().on_vkCmdEndRendering(rig.recording());
  rig.backend().on_vkCmdBeginRendering(rig.recording(), &rendering);
  rig.backend().on_vkCmdEndRenderingKHR(rig.recording());
  rig.backend().on_vkCmdEndQuery(rig.recording(), pool, 1u);
  CHECK_EQ(driven.passes_ended, 2u);
  CHECK_EQ(driven.queries_ended, 1u);
  CHECK(!rig.backend().lost());
  rig.backend().on_vkCmdBeginRendering(rig.recording(), &rendering);
  rig.backend().on_vkCmdEndQuery(rig.recording(), pool, 1u);
  CHECK_EQ(driven.queries_ended, 1u);
  CHECK(rig.backend().lost()); }
