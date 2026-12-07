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
};

RenderingDriver rendering;

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{
    properties->properties = {};
    properties->properties.limits.maxColorAttachments = 8u;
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
  VkRenderPassCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  create.attachmentCount = 1u;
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
  VkRenderPassCreateInfo2 create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2;
  create.attachmentCount = 1u;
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
