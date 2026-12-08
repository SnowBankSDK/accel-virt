#include "executor/vulkan/recorded_passes.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::RecordedPasses;

namespace {

constexpr std::uint64_t device = 0x1u;
constexpr std::uint64_t other_device = 0x2u;
constexpr std::uint64_t pass = 0x100u;
constexpr std::uint64_t viewed = 0x200u;
constexpr std::uint64_t legacy = 0x300u;
constexpr std::uint64_t recording = 0x1000u;
constexpr std::uint64_t secondary = 0x2000u;

VkRenderPassCreateInfo2 pass_of(const VkSubpassDescription2 *subpasses, std::uint32_t count)
{ VkRenderPassCreateInfo2 create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2;
  create.subpassCount = count;
  create.pSubpasses = subpasses;
  return create; }

VkSubpassDescription2 subpass_of(std::uint32_t view_mask)
{ VkSubpassDescription2 subpass = {};
  subpass.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2;
  subpass.viewMask = view_mask;
  return subpass; }

VkCommandBufferBeginInfo continuing(const VkCommandBufferInheritanceInfo &inherited)
{ VkCommandBufferBeginInfo begin = {};
  begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  begin.flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
  begin.pInheritanceInfo = &inherited;
  return begin; }

struct Rig {
    Rig() : passes(platform)
    { const VkSubpassDescription2 plain[2] = {subpass_of(0u), subpass_of(0u)};
      const VkSubpassDescription2 views[2] = {subpass_of(0x3u), subpass_of(0x1u)};
      CHECK_STATUS(passes.take(pass, device, pass_of(plain, 2u)), av::Status::ok);
      CHECK_STATUS(passes.take(viewed, device, pass_of(views, 2u)), av::Status::ok); }

    av::MockPlatform platform;
    RecordedPasses   passes;
};

}

TEST(recorded_passes, a_recording_moves_through_the_subpasses_its_pass_has_and_never_past_the_last)
{ Rig rig;
  CHECK_STATUS(rig.passes.begin(recording, pass), av::Status::ok);
  CHECK(rig.passes.next(recording));
  CHECK(!rig.passes.next(recording));
  rig.passes.end(recording);
  CHECK(!rig.passes.next(recording));
  CHECK_EQ(rig.passes.recordings(), 0u);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, views_count_the_bits_of_the_current_subpass_s_view_mask)
{ Rig rig;
  CHECK_EQ(rig.passes.views(recording), 1u);
  CHECK_STATUS(rig.passes.begin(recording, viewed), av::Status::ok);
  CHECK_EQ(rig.passes.views(recording), 2u);
  CHECK(rig.passes.next(recording));
  CHECK_EQ(rig.passes.views(recording), 1u);
  rig.passes.end(recording);
  CHECK_STATUS(rig.passes.render(recording, 0x7u), av::Status::ok);
  CHECK_EQ(rig.passes.views(recording), 3u);
  CHECK(!rig.passes.next(recording));
  CHECK_STATUS(rig.passes.render(recording, 0u), av::Status::ok);
  CHECK_EQ(rig.passes.views(recording), 1u);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, a_first_version_pass_takes_its_view_masks_from_its_multiview_info)
{ Rig rig;
  const VkSubpassDescription subpasses[2] = {};
  const std::uint32_t masks[2] = {0xFu, 0x3u};
  VkRenderPassMultiviewCreateInfo multiview = {};
  multiview.sType = VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO;
  multiview.subpassCount = 2u;
  multiview.pViewMasks = masks;
  VkRenderPassCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  create.pNext = &multiview;
  create.subpassCount = 2u;
  create.pSubpasses = subpasses;
  CHECK_STATUS(rig.passes.take(legacy, device, create), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, legacy), av::Status::ok);
  CHECK_EQ(rig.passes.views(recording), 4u);
  CHECK(rig.passes.next(recording));
  CHECK_EQ(rig.passes.views(recording), 2u);
  multiview.subpassCount = 1u;
  CHECK_STATUS(rig.passes.take(legacy, device, create), av::Status::invalid_parameter);
  create.pNext = nullptr;
  CHECK_STATUS(rig.passes.take(legacy, device, create), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, legacy), av::Status::ok);
  CHECK_EQ(rig.passes.views(recording), 1u);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, a_pass_never_made_is_not_begun_and_leaves_the_recording_outside_any_pass)
{ Rig rig;
  CHECK_STATUS(rig.passes.begin(recording, viewed), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, 0x999u), av::Status::invalid_parameter);
  CHECK_EQ(rig.passes.views(recording), 1u);
  CHECK(!rig.passes.next(recording));
  CHECK_STATUS(rig.passes.take(0u, device, pass_of(nullptr, 0u)), av::Status::invalid_parameter);
  CHECK_STATUS(rig.passes.take(legacy, device, pass_of(nullptr, 1u)), av::Status::invalid_parameter); }

TEST(recorded_passes, a_secondary_continues_the_subpass_or_rendering_it_inherits)
{ Rig rig;
  VkCommandBufferInheritanceInfo inherited = {};
  inherited.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
  inherited.renderPass = reinterpret_cast<VkRenderPass>(viewed);
  inherited.subpass = 0u;
  CHECK_STATUS(rig.passes.inherit(secondary, continuing(inherited)), av::Status::ok);
  CHECK_EQ(rig.passes.views(secondary), 2u);
  inherited.subpass = 5u;
  CHECK_STATUS(rig.passes.inherit(secondary, continuing(inherited)), av::Status::invalid_parameter);
  CHECK_EQ(rig.passes.views(secondary), 1u);
  VkCommandBufferInheritanceRenderingInfo rendering = {};
  rendering.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO;
  rendering.viewMask = 0xF0u;
  inherited.pNext = &rendering;
  inherited.renderPass = VK_NULL_HANDLE;
  CHECK_STATUS(rig.passes.inherit(secondary, continuing(inherited)), av::Status::ok);
  CHECK_EQ(rig.passes.views(secondary), 4u);
  VkCommandBufferBeginInfo plain = continuing(inherited);
  plain.flags = 0u;
  CHECK_STATUS(rig.passes.inherit(secondary, plain), av::Status::ok);
  CHECK_EQ(rig.passes.views(secondary), 1u);
  inherited.pNext = nullptr;
  CHECK_STATUS(rig.passes.inherit(secondary, continuing(inherited)), av::Status::ok);
  CHECK_EQ(rig.passes.recordings(), 0u); }

TEST(recorded_passes, forgetting_a_pass_device_or_recording_drops_what_it_kept)
{ Rig rig;
  const VkSubpassDescription2 elsewhere[1] = {subpass_of(0x3u)};
  CHECK_STATUS(rig.passes.take(legacy, other_device, pass_of(elsewhere, 1u)), av::Status::ok);
  CHECK_EQ(rig.passes.passes(), 3u);
  CHECK_STATUS(rig.passes.begin(recording, pass), av::Status::ok);
  rig.passes.forget_pass(pass);
  CHECK(!rig.passes.next(recording));
  rig.passes.forget_recording(recording);
  CHECK_EQ(rig.passes.recordings(), 0u);
  rig.passes.forget_device(device);
  CHECK_EQ(rig.passes.passes(), 1u);
  CHECK_STATUS(rig.passes.begin(recording, legacy), av::Status::ok);
  CHECK(rig.passes.invariants_hold());
  rig.passes.clear();
  CHECK_EQ(rig.passes.passes(), 0u);
  CHECK_EQ(rig.passes.recordings(), 0u);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, a_pass_made_again_replaces_its_subpasses)
{ Rig rig;
  const VkSubpassDescription2 one[1] = {subpass_of(0u)};
  CHECK_STATUS(rig.passes.take(pass, device, pass_of(one, 1u)), av::Status::ok);
  CHECK_EQ(rig.passes.passes(), 2u);
  CHECK_STATUS(rig.passes.begin(recording, pass), av::Status::ok);
  CHECK(!rig.passes.next(recording)); }
