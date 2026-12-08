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
constexpr std::uint64_t frame = 0x400u;
constexpr std::uint64_t cleared = 0x500u;
constexpr std::uint64_t one_view = 0x600u;
constexpr std::uint64_t four_views = 0x700u;
constexpr std::uint64_t imageless = 0x800u;
constexpr std::uint32_t far_index = 0x40000000u;

template <typename Handle>
Handle as(std::uint64_t value)
{ return reinterpret_cast<Handle>(static_cast<std::uintptr_t>(value)); }

VkAttachmentDescription2 attachment_of(VkFormat format, VkAttachmentLoadOp load, VkAttachmentLoadOp stencil_load)
{ VkAttachmentDescription2 attachment = {};
  attachment.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
  attachment.format = format;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = load;
  attachment.stencilLoadOp = stencil_load;
  return attachment; }

VkFramebufferCreateInfo framebuffer_of(std::uint64_t made_for, const VkImageView *views, std::uint32_t count)
{ VkFramebufferCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  create.renderPass = as<VkRenderPass>(made_for);
  create.attachmentCount = count;
  create.pAttachments = views;
  create.width = 64u;
  create.height = 64u;
  create.layers = 1u;
  return create; }

VkRenderPassBeginInfo begin_of(std::uint64_t begun, std::uint64_t framebuffer, const VkClearValue *clears = nullptr,
                               std::uint32_t clear_count = 0u)
{ VkRenderPassBeginInfo begin = {};
  begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  begin.renderPass = as<VkRenderPass>(begun);
  begin.framebuffer = as<VkFramebuffer>(framebuffer);
  begin.clearValueCount = clear_count;
  begin.pClearValues = clears;
  return begin; }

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
      CHECK_STATUS(passes.take(viewed, device, pass_of(views, 2u)), av::Status::ok);
      const VkFramebufferCreateInfo empty = framebuffer_of(pass, nullptr, 0u);
      CHECK(passes.frames(empty));
      CHECK_STATUS(passes.take(frame, device, empty), av::Status::ok); }

    // A pass of four attachments that all clear, and one subpass.
    void make_cleared()
    { const VkAttachmentDescription2 four[4] = {
          attachment_of(VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_DONT_CARE),
          attachment_of(VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_DONT_CARE),
          attachment_of(VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_DONT_CARE),
          attachment_of(VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_DONT_CARE)};
      const VkSubpassDescription2 one[1] = {subpass_of(0u)};
      VkRenderPassCreateInfo2 create = pass_of(one, 1u);
      create.attachmentCount = 4u;
      create.pAttachments = four;
      CHECK_STATUS(passes.take(cleared, device, create), av::Status::ok); }

    av::MockPlatform platform;
    RecordedPasses   passes;
};

}

TEST(recorded_passes, a_recording_moves_through_the_subpasses_its_pass_has_and_never_past_the_last)
{ Rig rig;
  CHECK_STATUS(rig.passes.begin(recording, begin_of(pass, frame)), av::Status::ok);
  CHECK(rig.passes.next(recording));
  CHECK(!rig.passes.next(recording));
  rig.passes.end(recording);
  CHECK(!rig.passes.next(recording));
  CHECK_EQ(rig.passes.recordings(), 0u);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, views_count_the_bits_of_the_current_subpass_s_view_mask)
{ Rig rig;
  CHECK_EQ(rig.passes.views(recording), 1u);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(viewed, frame)), av::Status::ok);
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
  CHECK_STATUS(rig.passes.begin(recording, begin_of(legacy, frame)), av::Status::ok);
  CHECK_EQ(rig.passes.views(recording), 4u);
  CHECK(rig.passes.next(recording));
  CHECK_EQ(rig.passes.views(recording), 2u);
  multiview.subpassCount = 1u;
  CHECK_STATUS(rig.passes.take(legacy, device, create), av::Status::invalid_parameter);
  create.pNext = nullptr;
  CHECK_STATUS(rig.passes.take(legacy, device, create), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(legacy, frame)), av::Status::ok);
  CHECK_EQ(rig.passes.views(recording), 1u);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, a_pass_never_made_is_not_begun_and_leaves_the_recording_outside_any_pass)
{ Rig rig;
  CHECK_STATUS(rig.passes.begin(recording, begin_of(viewed, frame)), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(0x999u, frame)), av::Status::invalid_parameter);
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
  CHECK_STATUS(rig.passes.begin(recording, begin_of(pass, frame)), av::Status::ok);
  rig.passes.forget(pass);
  CHECK(!rig.passes.next(recording));
  rig.passes.forget_recording(recording);
  CHECK_EQ(rig.passes.recordings(), 0u);
  rig.passes.forget_device(device);
  CHECK_EQ(rig.passes.passes(), 1u);
  CHECK_EQ(rig.passes.framebuffers(), 0u);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(legacy, frame)), av::Status::invalid_parameter);
  CHECK_STATUS(rig.passes.take(frame, other_device, framebuffer_of(legacy, nullptr, 0u)), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(legacy, frame)), av::Status::ok);
  CHECK_EQ(rig.passes.framebuffers(), 1u);
  CHECK(rig.passes.invariants_hold());
  rig.passes.clear();
  CHECK_EQ(rig.passes.passes(), 0u);
  CHECK_EQ(rig.passes.framebuffers(), 0u);
  CHECK_EQ(rig.passes.recordings(), 0u);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, a_pass_made_again_replaces_its_subpasses)
{ Rig rig;
  const VkSubpassDescription2 one[1] = {subpass_of(0u)};
  CHECK_STATUS(rig.passes.take(pass, device, pass_of(one, 1u)), av::Status::ok);
  CHECK_EQ(rig.passes.passes(), 2u);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(pass, frame)), av::Status::ok);
  CHECK(!rig.passes.next(recording)); }

TEST(recorded_passes, a_framebuffer_is_admitted_only_with_a_view_for_each_attachment_of_its_pass)
{ Rig rig;
  rig.make_cleared();
  const VkImageView views[4] = {as<VkImageView>(0xA1u), as<VkImageView>(0xA2u), as<VkImageView>(0xA3u),
                                as<VkImageView>(0xA4u)};
  CHECK(rig.passes.frames(framebuffer_of(cleared, views, 4u)));
  CHECK(!rig.passes.frames(framebuffer_of(cleared, views, 1u)));
  CHECK(!rig.passes.frames(framebuffer_of(cleared, views, 3u)));
  CHECK(!rig.passes.frames(framebuffer_of(cleared, views, 5u)));
  CHECK(!rig.passes.frames(framebuffer_of(cleared, nullptr, 4u)));
  const VkImageView holed[4] = {as<VkImageView>(0xA1u), VK_NULL_HANDLE, as<VkImageView>(0xA3u), as<VkImageView>(0xA4u)};
  CHECK(!rig.passes.frames(framebuffer_of(cleared, holed, 4u)));
  CHECK(!rig.passes.frames(framebuffer_of(0x999u, nullptr, 0u)));
  CHECK(!rig.passes.frames(framebuffer_of(pass, views, 1u)));
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, an_imageless_framebuffer_describes_all_or_none_of_its_pass_s_attachments)
{ Rig rig;
  rig.make_cleared();
  VkFramebufferAttachmentImageInfo images[4] = {};
  VkFramebufferAttachmentsCreateInfo described = {};
  described.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO;
  described.attachmentImageInfoCount = 4u;
  described.pAttachmentImageInfos = images;
  VkFramebufferCreateInfo create = framebuffer_of(cleared, nullptr, 4u);
  create.flags = VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT;
  CHECK(!rig.passes.frames(create));
  create.pNext = &described;
  CHECK(rig.passes.frames(create));
  described.attachmentImageInfoCount = 1u;
  CHECK(!rig.passes.frames(create));
  described.attachmentImageInfoCount = 0u;
  CHECK(rig.passes.frames(create));
  create.attachmentCount = 1u;
  CHECK(!rig.passes.frames(create)); }

TEST(recorded_passes, a_begin_with_a_framebuffer_made_for_fewer_attachments_than_its_pass_has_is_refused)
{ Rig rig;
  rig.make_cleared();
  const VkClearValue clears[4] = {};
  const VkImageView view = as<VkImageView>(0xA1u);
  const VkAttachmentDescription2 single[1] = {
      attachment_of(VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD)};
  const VkSubpassDescription2 one[1] = {subpass_of(0u)};
  VkRenderPassCreateInfo2 narrow = pass_of(one, 1u);
  narrow.attachmentCount = 1u;
  narrow.pAttachments = single;
  CHECK_STATUS(rig.passes.take(legacy, device, narrow), av::Status::ok);
  CHECK_STATUS(rig.passes.take(one_view, device, framebuffer_of(legacy, &view, 1u)), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(legacy, one_view)), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(cleared, one_view, clears, 4u)), av::Status::invalid_parameter);
  CHECK_EQ(rig.passes.recordings(), 0u);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(cleared, frame, clears, 4u)), av::Status::invalid_parameter);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(cleared, 0x999u, clears, 4u)), av::Status::invalid_parameter);
  CHECK_EQ(rig.passes.recordings(), 0u);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, a_begin_gives_a_clear_value_for_every_attachment_up_to_the_last_one_its_pass_clears)
{ Rig rig;
  rig.make_cleared();
  const VkImageView views[4] = {as<VkImageView>(0xA1u), as<VkImageView>(0xA2u), as<VkImageView>(0xA3u),
                                as<VkImageView>(0xA4u)};
  CHECK_STATUS(rig.passes.take(four_views, device, framebuffer_of(cleared, views, 4u)), av::Status::ok);
  const VkClearValue clears[5] = {};
  CHECK_STATUS(rig.passes.begin(recording, begin_of(cleared, four_views)), av::Status::invalid_parameter);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(cleared, four_views, clears, 3u)), av::Status::invalid_parameter);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(cleared, four_views, nullptr, 4u)), av::Status::invalid_parameter);
  CHECK_EQ(rig.passes.recordings(), 0u);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(cleared, four_views, clears, 4u)), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(cleared, four_views, clears, 5u)), av::Status::ok);
  CHECK_EQ(rig.passes.recordings(), 1u);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, only_a_clearing_load_op_or_a_stencil_format_s_clearing_stencil_load_op_needs_a_clear_value)
{ Rig rig;
  const VkSubpassDescription2 one[1] = {subpass_of(0u)};
  const VkImageView views[3] = {as<VkImageView>(0xA1u), as<VkImageView>(0xA2u), as<VkImageView>(0xA3u)};
  const VkClearValue clears[3] = {};
  struct Case {
      VkFormat           last_format;
      VkAttachmentLoadOp last_stencil;
      std::uint32_t      needed;
  };
  const Case cases[] = {{VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR, 2u},
                        {VK_FORMAT_D32_SFLOAT, VK_ATTACHMENT_LOAD_OP_CLEAR, 2u},
                        {VK_FORMAT_D24_UNORM_S8_UINT, VK_ATTACHMENT_LOAD_OP_CLEAR, 3u},
                        {VK_FORMAT_S8_UINT, VK_ATTACHMENT_LOAD_OP_CLEAR, 3u},
                        {VK_FORMAT_D24_UNORM_S8_UINT, VK_ATTACHMENT_LOAD_OP_LOAD, 2u}};
  for (const Case &asked : cases) {
      const VkAttachmentDescription2 three[3] = {
          attachment_of(VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_CLEAR),
          attachment_of(VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_LOAD),
          attachment_of(asked.last_format, VK_ATTACHMENT_LOAD_OP_LOAD, asked.last_stencil)};
      VkRenderPassCreateInfo2 create = pass_of(one, 1u);
      create.attachmentCount = 3u;
      create.pAttachments = three;
      CHECK_STATUS(rig.passes.take(legacy, device, create), av::Status::ok);
      CHECK_STATUS(rig.passes.take(one_view, device, framebuffer_of(legacy, views, 3u)), av::Status::ok);
      CHECK_STATUS(rig.passes.begin(recording, begin_of(legacy, one_view, clears, asked.needed - 1u)),
                   av::Status::invalid_parameter);
      CHECK_STATUS(rig.passes.begin(recording, begin_of(legacy, one_view, clears, asked.needed)), av::Status::ok);
  }
  VkAttachmentDescription first[1] = {};
  first[0].format = VK_FORMAT_D24_UNORM_S8_UINT;
  first[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  first[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  const VkSubpassDescription subpass = {};
  VkRenderPassCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  create.attachmentCount = 1u;
  create.pAttachments = first;
  create.subpassCount = 1u;
  create.pSubpasses = &subpass;
  CHECK_STATUS(rig.passes.take(legacy, device, create), av::Status::ok);
  CHECK_STATUS(rig.passes.take(one_view, device, framebuffer_of(legacy, views, 1u)), av::Status::ok);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(legacy, one_view)), av::Status::invalid_parameter);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(legacy, one_view, clears, 1u)), av::Status::ok);
  create.pAttachments = nullptr;
  CHECK_STATUS(rig.passes.take(legacy, device, create), av::Status::invalid_parameter);
  CHECK(rig.passes.invariants_hold()); }

TEST(recorded_passes, an_imageless_framebuffer_is_begun_only_with_a_view_for_each_attachment)
{ Rig rig;
  rig.make_cleared();
  VkFramebufferAttachmentImageInfo images[4] = {};
  VkFramebufferAttachmentsCreateInfo described = {};
  described.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO;
  described.attachmentImageInfoCount = 4u;
  described.pAttachmentImageInfos = images;
  VkFramebufferCreateInfo create = framebuffer_of(cleared, nullptr, 4u);
  create.flags = VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT;
  create.pNext = &described;
  CHECK_STATUS(rig.passes.take(imageless, device, create), av::Status::ok);
  const VkClearValue clears[4] = {};
  VkRenderPassBeginInfo begin = begin_of(cleared, imageless, clears, 4u);
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::invalid_parameter);
  const VkImageView views[4] = {as<VkImageView>(0xA1u), as<VkImageView>(0xA2u), as<VkImageView>(0xA3u),
                                as<VkImageView>(0xA4u)};
  VkRenderPassAttachmentBeginInfo given = {};
  given.sType = VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO;
  given.attachmentCount = 1u;
  given.pAttachments = views;
  begin.pNext = &given;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::invalid_parameter);
  given.attachmentCount = 4u;
  given.pAttachments = nullptr;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::invalid_parameter);
  const VkImageView holed[4] = {as<VkImageView>(0xA1u), as<VkImageView>(0xA2u), VK_NULL_HANDLE, as<VkImageView>(0xA4u)};
  given.pAttachments = holed;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::invalid_parameter);
  CHECK_EQ(rig.passes.recordings(), 0u);
  given.pAttachments = views;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::ok);
  CHECK_EQ(rig.passes.recordings(), 1u); }

TEST(recorded_passes, begin_sample_locations_name_only_attachments_and_subpasses_the_pass_has)
{ Rig rig;
  rig.make_cleared();
  const VkImageView views[4] = {as<VkImageView>(0xA1u), as<VkImageView>(0xA2u), as<VkImageView>(0xA3u),
                                as<VkImageView>(0xA4u)};
  CHECK_STATUS(rig.passes.take(four_views, device, framebuffer_of(cleared, views, 4u)), av::Status::ok);
  const VkClearValue clears[4] = {};
  VkAttachmentSampleLocationsEXT initial = {};
  initial.attachmentIndex = 3u;
  VkSubpassSampleLocationsEXT after = {};
  after.subpassIndex = 0u;
  VkRenderPassSampleLocationsBeginInfoEXT locations = {};
  locations.sType = VK_STRUCTURE_TYPE_RENDER_PASS_SAMPLE_LOCATIONS_BEGIN_INFO_EXT;
  locations.attachmentInitialSampleLocationsCount = 1u;
  locations.pAttachmentInitialSampleLocations = &initial;
  locations.postSubpassSampleLocationsCount = 1u;
  locations.pPostSubpassSampleLocations = &after;
  VkRenderPassBeginInfo begin = begin_of(cleared, four_views, clears, 4u);
  begin.pNext = &locations;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::ok);
  initial.attachmentIndex = 4u;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::invalid_parameter);
  initial.attachmentIndex = 0u;
  after.subpassIndex = 1u;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::invalid_parameter);
  after.subpassIndex = far_index;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::invalid_parameter);
  after.subpassIndex = 0u;
  locations.pPostSubpassSampleLocations = nullptr;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::invalid_parameter);
  locations.postSubpassSampleLocationsCount = 0u;
  locations.pAttachmentInitialSampleLocations = nullptr;
  CHECK_STATUS(rig.passes.begin(recording, begin), av::Status::invalid_parameter);
  CHECK_EQ(rig.passes.recordings(), 0u); }

TEST(recorded_passes, a_pipeline_s_subpass_is_one_its_pass_has)
{ Rig rig;
  CHECK(rig.passes.has_subpass(pass, 0u));
  CHECK(rig.passes.has_subpass(pass, 1u));
  CHECK(!rig.passes.has_subpass(pass, 2u));
  CHECK(!rig.passes.has_subpass(pass, 1000u));
  CHECK(!rig.passes.has_subpass(0x999u, 0u));
  rig.passes.forget(pass);
  CHECK(!rig.passes.has_subpass(pass, 0u)); }

TEST(recorded_passes, a_secondary_inherits_only_a_framebuffer_of_its_pass_s_attachment_count)
{ Rig rig;
  rig.make_cleared();
  VkCommandBufferInheritanceInfo inherited = {};
  inherited.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
  inherited.renderPass = as<VkRenderPass>(cleared);
  inherited.framebuffer = as<VkFramebuffer>(frame);
  CHECK_STATUS(rig.passes.inherit(secondary, continuing(inherited)), av::Status::invalid_parameter);
  inherited.framebuffer = as<VkFramebuffer>(0x999u);
  CHECK_STATUS(rig.passes.inherit(secondary, continuing(inherited)), av::Status::invalid_parameter);
  CHECK_EQ(rig.passes.recordings(), 0u);
  inherited.framebuffer = VK_NULL_HANDLE;
  CHECK_STATUS(rig.passes.inherit(secondary, continuing(inherited)), av::Status::ok);
  inherited.renderPass = as<VkRenderPass>(pass);
  inherited.framebuffer = as<VkFramebuffer>(frame);
  CHECK_STATUS(rig.passes.inherit(secondary, continuing(inherited)), av::Status::ok);
  CHECK_EQ(rig.passes.recordings(), 1u); }

TEST(recorded_passes, a_framebuffer_is_forgotten_with_its_handle_and_never_taken_for_a_pass)
{ Rig rig;
  CHECK_EQ(rig.passes.framebuffers(), 1u);
  CHECK_STATUS(rig.passes.take(0u, device, framebuffer_of(pass, nullptr, 0u)), av::Status::invalid_parameter);
  CHECK(!rig.passes.has_subpass(frame, 0u));
  CHECK_STATUS(rig.passes.take(frame, device, framebuffer_of(pass, nullptr, 0u)), av::Status::ok);
  CHECK_EQ(rig.passes.framebuffers(), 1u);
  rig.passes.forget(frame);
  CHECK_EQ(rig.passes.framebuffers(), 0u);
  CHECK_EQ(rig.passes.passes(), 2u);
  CHECK_STATUS(rig.passes.begin(recording, begin_of(pass, frame)), av::Status::invalid_parameter);
  CHECK(rig.passes.invariants_hold()); }
