#include "executor/vulkan/vulkan_fence_targets.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>

using av::VulkanFenceTargets;

namespace {

template <typename H>
H as_handle(std::uintptr_t raw)
{ return reinterpret_cast<H>(raw); }

const VkFence     fence = as_handle<VkFence>(0x10u);
const VkFence     other_fence = as_handle<VkFence>(0x20u);
const VkSemaphore timeline = as_handle<VkSemaphore>(0x100u);
const VkSemaphore other_timeline = as_handle<VkSemaphore>(0x200u);

}

TEST(vulkan_fence_targets, a_fence_maps_to_the_timeline_value_its_submission_signals_and_a_resubmit_replaces_it)
{ av::FailingBlocks       blocks;
  VulkanFenceTargets      targets(blocks);
  VulkanFenceTargets::Target found = {};
  CHECK(!targets.find(fence, found));
  targets.note(fence, timeline, 3u);
  CHECK(targets.find(fence, found));
  CHECK(found.semaphore_ == timeline);
  CHECK_EQ(found.value_, 3u);
  CHECK(!targets.find(other_fence, found));
  targets.note(fence, other_timeline, 9u);
  CHECK(targets.find(fence, found));
  CHECK(found.semaphore_ == other_timeline);
  CHECK_EQ(found.value_, 9u); }

TEST(vulkan_fence_targets, forgetting_a_fence_or_clearing_drops_its_target_and_leaves_the_rest)
{ av::FailingBlocks       blocks;
  VulkanFenceTargets      targets(blocks);
  VulkanFenceTargets::Target found = {};
  targets.note(fence, timeline, 3u);
  targets.note(other_fence, timeline, 4u);
  targets.forget(fence);
  CHECK(!targets.find(fence, found));
  CHECK(targets.find(other_fence, found));
  CHECK_EQ(found.value_, 4u);
  targets.forget(fence);
  targets.clear();
  CHECK(!targets.find(other_fence, found)); }
