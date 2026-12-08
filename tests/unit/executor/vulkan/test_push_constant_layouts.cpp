#include "executor/vulkan/push_constant_layouts.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::PushConstantLayouts;

namespace {

constexpr std::uint64_t layout = 0x40u;
constexpr std::uint64_t device = 0x1u;
constexpr VkShaderStageFlags vertex = VK_SHADER_STAGE_VERTEX_BIT;
constexpr VkShaderStageFlags fragment = VK_SHADER_STAGE_FRAGMENT_BIT;

VkPushConstantRange range_of(VkShaderStageFlags stages, std::uint32_t offset, std::uint32_t size)
{ return VkPushConstantRange{stages, offset, size}; }

}

TEST(push_constant_layouts, a_push_inside_the_range_of_each_of_its_stages_is_admitted)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  layouts.limit(128u);
  const VkPushConstantRange ranges[2] = {range_of(vertex, 0u, 16u), range_of(fragment, 16u, 16u)};
  CHECK_STATUS(layouts.take(layout, device, ranges, 2u), av::Status::ok);
  CHECK(layouts.admits(layout, vertex, 0u, 16u));
  CHECK(layouts.admits(layout, fragment, 16u, 16u));
  CHECK(layouts.admits(layout, fragment, 28u, 4u));
  CHECK(!layouts.admits(layout, vertex, 8u, 16u));
  CHECK(!layouts.admits(layout, fragment, 12u, 8u));
  CHECK(!layouts.admits(layout, vertex | fragment, 0u, 4u));
  CHECK(!layouts.admits(layout, VK_SHADER_STAGE_COMPUTE_BIT, 0u, 4u));
  CHECK(layouts.invariants_hold()); }

TEST(push_constant_layouts, a_range_shared_by_two_stages_admits_a_push_for_both)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  layouts.limit(256u);
  const VkPushConstantRange ranges[1] = {range_of(vertex | fragment, 64u, 64u)};
  CHECK_STATUS(layouts.take(layout, device, ranges, 1u), av::Status::ok);
  CHECK(layouts.admits(layout, vertex | fragment, 64u, 64u));
  CHECK(!layouts.admits(layout, vertex | fragment, 60u, 8u));
  CHECK(!layouts.admits(layout, vertex, 124u, 8u)); }

TEST(push_constant_layouts, a_push_past_the_device_limit_is_refused_even_inside_a_declared_range)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  layouts.limit(128u);
  const VkPushConstantRange ranges[1] = {range_of(vertex, 0u, 0xFFFFFFFCu)};
  CHECK_STATUS(layouts.take(layout, device, ranges, 1u), av::Status::ok);
  CHECK(layouts.admits(layout, vertex, 120u, 8u));
  CHECK(!layouts.admits(layout, vertex, 124u, 8u));
  CHECK(!layouts.admits(layout, vertex, 128u, 4u)); }

TEST(push_constant_layouts, an_offset_and_size_that_wrap_32_bits_are_refused)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  layouts.limit(0xFFFFFFFFu);
  const VkPushConstantRange ranges[1] = {range_of(vertex, 0u, 0xFFFFFFFCu)};
  CHECK_STATUS(layouts.take(layout, device, ranges, 1u), av::Status::ok);
  CHECK(!layouts.admits(layout, vertex, 0xFFFFFFF8u, 16u));
  CHECK(!layouts.admits(layout, vertex, 0xFFFFFFFCu, 8u));
  CHECK(layouts.admits(layout, vertex, 0xFFFFFFF8u, 4u)); }

TEST(push_constant_layouts, a_push_not_in_whole_words_is_refused)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  layouts.limit(128u);
  const VkPushConstantRange ranges[1] = {range_of(vertex, 0u, 128u)};
  CHECK_STATUS(layouts.take(layout, device, ranges, 1u), av::Status::ok);
  CHECK(!layouts.admits(layout, vertex, 2u, 4u));
  CHECK(!layouts.admits(layout, vertex, 0u, 6u));
  CHECK(layouts.admits(layout, vertex, 4u, 4u)); }

TEST(push_constant_layouts, a_layout_never_taken_or_a_device_limit_never_learnt_admits_nothing)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  const VkPushConstantRange ranges[1] = {range_of(vertex, 0u, 64u)};
  CHECK_STATUS(layouts.take(layout, device, ranges, 1u), av::Status::ok);
  CHECK(!layouts.admits(layout, vertex, 0u, 4u));
  layouts.limit(64u);
  CHECK(layouts.admits(layout, vertex, 0u, 4u));
  CHECK(!layouts.admits(layout + 1u, vertex, 0u, 4u)); }

TEST(push_constant_layouts, a_layout_with_no_ranges_admits_no_push)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  layouts.limit(128u);
  CHECK_STATUS(layouts.take(layout, device, nullptr, 0u), av::Status::ok);
  CHECK(!layouts.admits(layout, vertex, 0u, 4u));
  CHECK_EQ(layouts.count(), 1u); }

TEST(push_constant_layouts, more_ranges_than_stage_bits_a_missing_array_or_a_null_layout_are_refused)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  VkPushConstantRange ranges[PushConstantLayouts::most_ranges + 1u] = {};
  for (std::uint32_t at = 0u; at <= PushConstantLayouts::most_ranges; at++) ranges[at] = range_of(vertex, 0u, 4u);
  CHECK_STATUS(layouts.take(layout, device, ranges, PushConstantLayouts::most_ranges + 1u), av::Status::invalid_parameter);
  CHECK_STATUS(layouts.take(layout, device, nullptr, 1u), av::Status::invalid_parameter);
  CHECK_STATUS(layouts.take(0u, device, ranges, 1u), av::Status::invalid_parameter);
  CHECK_EQ(layouts.count(), 0u);
  CHECK_STATUS(layouts.take(layout, device, ranges, PushConstantLayouts::most_ranges), av::Status::ok);
  CHECK_EQ(layouts.count(), 1u);
  CHECK(layouts.invariants_hold()); }

TEST(push_constant_layouts, taking_a_layout_again_replaces_its_ranges_and_forgetting_drops_them)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  layouts.limit(128u);
  const VkPushConstantRange first[1] = {range_of(vertex, 0u, 16u)};
  const VkPushConstantRange second[1] = {range_of(fragment, 0u, 16u)};
  CHECK_STATUS(layouts.take(layout, device, first, 1u), av::Status::ok);
  CHECK_STATUS(layouts.take(layout, device, second, 1u), av::Status::ok);
  CHECK_EQ(layouts.count(), 1u);
  CHECK(!layouts.admits(layout, vertex, 0u, 16u));
  CHECK(layouts.admits(layout, fragment, 0u, 16u));
  layouts.forget(layout);
  CHECK(!layouts.admits(layout, fragment, 0u, 16u));
  CHECK_EQ(layouts.count(), 0u);
  CHECK_STATUS(layouts.take(layout, device, first, 1u), av::Status::ok);
  CHECK_STATUS(layouts.take(layout + 1u, device + 1u, first, 1u), av::Status::ok);
  layouts.forget_device(device);
  CHECK_EQ(layouts.count(), 1u);
  CHECK(layouts.admits(layout + 1u, vertex, 0u, 16u));
  CHECK(layouts.invariants_hold()); }

TEST(push_constant_layouts, a_layout_s_ranges_fit_only_as_words_inside_the_device_s_push_constant_size)
{ av::MockPlatform platform;
  PushConstantLayouts layouts(platform);
  const VkPushConstantRange whole[2] = {range_of(vertex, 0u, 64u), range_of(fragment, 64u, 64u)};
  CHECK(!layouts.fits(whole, 2u));
  CHECK(layouts.fits(nullptr, 0u));
  layouts.limit(128u);
  CHECK(layouts.fits(whole, 2u));
  CHECK(layouts.fits(whole, 0u));
  CHECK(!layouts.fits(nullptr, 1u));
  const VkPushConstantRange refused[] = {range_of(vertex, 0u, 0x10000u), range_of(vertex, 4u, 128u),
                                         range_of(vertex, 128u, 4u),     range_of(vertex, 2u, 4u),
                                         range_of(vertex, 0u, 6u),       range_of(0u, 0u, 4u),
                                         range_of(vertex, 0u, 0u),       range_of(vertex, 0xFFFFFFFCu, 8u)};
  for (const VkPushConstantRange &range : refused) {
      const VkPushConstantRange pair[2] = {whole[0], range};
      CHECK(!layouts.fits(pair, 2u));
  }
  CHECK(layouts.fits(refused, 0u));
  const VkPushConstantRange last[1] = {range_of(vertex, 124u, 4u)};
  CHECK(layouts.fits(last, 1u));
  VkPushConstantRange many[33] = {};
  for (VkPushConstantRange &range : many) range = range_of(vertex, 0u, 4u);
  CHECK(layouts.fits(many, 32u));
  CHECK(!layouts.fits(many, 33u)); }
