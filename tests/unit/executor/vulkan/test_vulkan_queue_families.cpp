#include "core/platform/block_source.hpp"
#include "executor/shim/host_heap.hpp"
#include "executor/vulkan/vulkan_queue_families.hpp"
#include "harness/framework/test_registry.hpp"

#include <vulkan/vulkan_core.h>

#include <cstdint>

namespace {

constexpr std::uint64_t physical = 0x20u;
constexpr std::uint64_t device = 0x30u;
constexpr std::uint64_t other_device = 0x31u;
constexpr std::uint64_t pool = 0x40u;
constexpr std::uint64_t queue = 0x50u;
constexpr std::uint32_t graphics = 0u;
constexpr std::uint32_t compute = 1u;
constexpr std::uint32_t video = 2u;
constexpr std::uint32_t offered_families = 3u;
constexpr std::uint32_t far_family = 0x40000000u;

constexpr VkQueueFamilyProperties offered[offered_families] = {
    {VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_PROTECTED_BIT, 16u, 0u, {1u, 1u, 1u}},
    {VK_QUEUE_COMPUTE_BIT, 4u, 0u, {1u, 1u, 1u}},
    {VK_QUEUE_VIDEO_DECODE_BIT_KHR, 1u, 0u, {1u, 1u, 1u}},
};

struct Shape {
    Shape() : queues{}, create{}
    { create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
      create.pQueueCreateInfos = queues; }

    Shape &with(std::uint32_t family, std::uint32_t count, VkDeviceQueueCreateFlags flags = 0u)
    { VkDeviceQueueCreateInfo &named = queues[create.queueCreateInfoCount++];
      named.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
      named.flags = flags;
      named.queueFamilyIndex = family;
      named.queueCount = count;
      return *this; }

    VkDeviceQueueCreateInfo queues[8];
    VkDeviceCreateInfo      create;
};

struct Rig {
    Rig() : families(heap) { CHECK(families.learn(physical, offered, offered_families) == av::Status::ok); }

    av::Status open(const Shape &shape, std::uint64_t made = device) { return families.open(made, physical, shape.create); }

    av::HostHeap            heap;
    av::VulkanQueueFamilies families;
};

VkImageMemoryBarrier image_transfer(std::uint32_t source, std::uint32_t destination)
{ VkImageMemoryBarrier barrier = {};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.srcQueueFamilyIndex = source;
  barrier.dstQueueFamilyIndex = destination;
  return barrier; }

}

TEST(vulkan_queue_families, a_device_names_only_families_its_physical_device_offers_with_no_more_queues_than_each_has)
{ Rig rig;
  CHECK(rig.families.admits(physical, Shape().with(graphics, 16u).with(compute, 4u).with(video, 1u).create));
  CHECK(rig.families.admits(physical, Shape().create));
  CHECK(!rig.families.admits(physical, Shape().with(offered_families, 1u).create));
  CHECK(!rig.families.admits(physical, Shape().with(9u, 1u).create));
  CHECK(!rig.families.admits(physical, Shape().with(far_family, 1u).create));
  CHECK(!rig.families.admits(physical, Shape().with(graphics, 17u).create));
  CHECK(!rig.families.admits(physical, Shape().with(compute, 0u).create));
  CHECK(!rig.families.admits(physical + 1u, Shape().with(graphics, 1u).create));
  CHECK(rig.families.open(device, physical, Shape().with(9u, 1u).create) == av::Status::invalid_parameter);
  CHECK(!rig.families.holds_family(device, graphics));
  CHECK(rig.families.invariants_hold()); }

TEST(vulkan_queue_families, a_family_is_named_once_per_protection_and_protected_only_where_offered)
{ Rig rig;
  CHECK(!rig.families.admits(physical, Shape().with(compute, 1u).with(compute, 1u).create));
  CHECK(rig.families.admits(physical, Shape().with(graphics, 1u).with(graphics, 1u, VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT).create));
  CHECK(!rig.families.admits(physical, Shape().with(compute, 1u, VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT).create));
  CHECK(!rig.families.admits(physical, Shape().with(graphics, 1u, 0x80u).create)); }

TEST(vulkan_queue_families, a_queue_is_one_its_device_was_created_with_in_family_index_and_protection)
{ Rig rig;
  CHECK(rig.open(Shape().with(graphics, 2u).with(graphics, 1u, VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT)) == av::Status::ok);
  CHECK(rig.families.admits_queue(device, graphics, 0u, 0u));
  CHECK(rig.families.admits_queue(device, graphics, 1u, 0u));
  CHECK(!rig.families.admits_queue(device, graphics, 2u, 0u));
  CHECK(rig.families.admits_queue(device, graphics, 0u, VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT));
  CHECK(!rig.families.admits_queue(device, graphics, 1u, VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT));
  CHECK(!rig.families.admits_queue(device, graphics, 0u, 0x80u));
  CHECK(!rig.families.admits_queue(device, compute, 0u, 0u));
  CHECK(!rig.families.admits_queue(device, far_family, 0u, 0u));
  CHECK(!rig.families.admits_queue(other_device, graphics, 0u, 0u));
  CHECK(rig.families.invariants_hold()); }

TEST(vulkan_queue_families, a_pool_is_for_a_family_its_device_has_and_a_graphics_or_compute_one_also_transfers)
{ Rig rig;
  CHECK(rig.open(Shape().with(graphics, 1u).with(compute, 1u).with(video, 1u)) == av::Status::ok);
  CHECK(rig.families.record(pool, device, graphics) == av::Status::ok);
  CHECK(rig.families.record(pool + 1u, device, compute) == av::Status::ok);
  CHECK(rig.families.record(pool + 2u, device, video) == av::Status::ok);
  CHECK((rig.families.flags_of(pool) & VK_QUEUE_TRANSFER_BIT) != 0u);
  CHECK((rig.families.flags_of(pool + 1u) & VK_QUEUE_TRANSFER_BIT) != 0u);
  CHECK((rig.families.flags_of(pool + 1u) & VK_QUEUE_GRAPHICS_BIT) == 0u);
  CHECK_EQ(rig.families.flags_of(pool + 2u), static_cast<std::uint32_t>(VK_QUEUE_VIDEO_DECODE_BIT_KHR));
  CHECK_EQ(rig.families.count(), 3u);
  CHECK(rig.families.invariants_hold()); }

TEST(vulkan_queue_families, a_pool_or_queue_of_a_family_the_device_was_not_created_with_is_refused)
{ Rig rig;
  CHECK(rig.open(Shape().with(graphics, 1u)) == av::Status::ok);
  CHECK(!rig.families.holds_family(device, compute));
  CHECK(!rig.families.holds_family(device, far_family));
  CHECK(rig.families.record(pool, device, compute) == av::Status::invalid_parameter);
  CHECK(rig.families.record(pool, other_device, graphics) == av::Status::invalid_parameter);
  CHECK(rig.families.record(0u, device, graphics) == av::Status::invalid_parameter);
  CHECK(rig.families.queue_made(queue, device, compute) == av::Status::invalid_parameter);
  CHECK(rig.families.queue_made(0u, device, graphics) == av::Status::invalid_parameter);
  CHECK_EQ(rig.families.count(), 0u);
  CHECK_EQ(rig.families.flags_of(pool), 0u); }

TEST(vulkan_queue_families, a_command_buffer_runs_only_on_a_queue_of_its_pool_s_family_and_device)
{ Rig rig;
  CHECK(rig.open(Shape().with(graphics, 1u).with(compute, 1u)) == av::Status::ok);
  CHECK(rig.open(Shape().with(graphics, 1u), other_device) == av::Status::ok);
  CHECK(rig.families.record(pool, device, graphics) == av::Status::ok);
  CHECK(rig.families.record(pool + 1u, device, compute) == av::Status::ok);
  CHECK(rig.families.record(pool + 2u, other_device, graphics) == av::Status::ok);
  CHECK(rig.families.queue_made(queue, device, graphics) == av::Status::ok);
  CHECK(rig.families.queue_made(queue + 1u, device, compute) == av::Status::ok);
  CHECK(rig.families.runs_on(pool, queue));
  CHECK(rig.families.runs_on(pool + 1u, queue + 1u));
  CHECK(!rig.families.runs_on(pool, queue + 1u));
  CHECK(!rig.families.runs_on(pool + 1u, queue));
  CHECK(!rig.families.runs_on(pool + 2u, queue));
  CHECK(!rig.families.runs_on(pool + 3u, queue));
  CHECK(!rig.families.runs_on(pool, queue + 2u));
  CHECK(rig.families.same_family(pool, pool));
  CHECK(!rig.families.same_family(pool, pool + 1u));
  CHECK(!rig.families.same_family(pool, pool + 2u));
  CHECK(!rig.families.same_family(pool, pool + 3u));
  CHECK(rig.families.invariants_hold()); }

TEST(vulkan_queue_families, closing_a_device_forgets_its_queues_and_pools_and_forgetting_a_pool_forgets_only_it)
{ Rig rig;
  CHECK(rig.open(Shape().with(graphics, 1u)) == av::Status::ok);
  CHECK(rig.open(Shape().with(graphics, 1u), other_device) == av::Status::ok);
  CHECK(rig.families.record(pool, device, graphics) == av::Status::ok);
  CHECK(rig.families.record(pool + 1u, device, graphics) == av::Status::ok);
  CHECK(rig.families.record(pool + 2u, other_device, graphics) == av::Status::ok);
  CHECK(rig.families.queue_made(queue, device, graphics) == av::Status::ok);
  rig.families.forget(pool + 1u);
  CHECK_EQ(rig.families.count(), 2u);
  rig.families.close(device);
  CHECK_EQ(rig.families.count(), 1u);
  CHECK(!rig.families.runs_on(pool, queue));
  CHECK(!rig.families.admits_queue(device, graphics, 0u, 0u));
  CHECK(rig.families.holds_family(other_device, graphics));
  CHECK(rig.families.invariants_hold());
  rig.families.clear();
  CHECK_EQ(rig.families.count(), 0u);
  CHECK(!rig.families.holds_family(other_device, graphics));
  CHECK(!rig.families.admits(physical, Shape().create)); }

TEST(vulkan_queue_families, a_concurrent_resource_shares_between_two_or_more_distinct_offered_families)
{ Rig rig;
  CHECK(rig.open(Shape().with(graphics, 1u)) == av::Status::ok);
  const std::uint32_t two[2] = {graphics, compute};
  const std::uint32_t far[2] = {graphics, far_family};
  const std::uint32_t past[2] = {graphics, offered_families};
  const std::uint32_t twice[2] = {compute, compute};
  const std::uint32_t every[3] = {graphics, compute, video};
  const std::uint32_t ignored[2] = {graphics, VK_QUEUE_FAMILY_IGNORED};
  CHECK(rig.families.shares(device, VK_SHARING_MODE_CONCURRENT, 2u, two));
  CHECK(rig.families.shares(device, VK_SHARING_MODE_CONCURRENT, 3u, every));
  CHECK(rig.families.shares(device, VK_SHARING_MODE_EXCLUSIVE, 2u, far));
  CHECK(!rig.families.shares(device, VK_SHARING_MODE_CONCURRENT, 2u, far));
  CHECK(!rig.families.shares(device, VK_SHARING_MODE_CONCURRENT, 2u, past));
  CHECK(!rig.families.shares(device, VK_SHARING_MODE_CONCURRENT, 2u, twice));
  CHECK(!rig.families.shares(device, VK_SHARING_MODE_CONCURRENT, 2u, ignored));
  CHECK(!rig.families.shares(device, VK_SHARING_MODE_CONCURRENT, 1u, two));
  CHECK(!rig.families.shares(device, VK_SHARING_MODE_CONCURRENT, 0x10000u, two));
  CHECK(!rig.families.shares(device, VK_SHARING_MODE_CONCURRENT, 2u, nullptr));
  CHECK(!rig.families.shares(device, static_cast<VkSharingMode>(2), 2u, two));
  CHECK(!rig.families.shares(other_device, VK_SHARING_MODE_CONCURRENT, 2u, two));
  CHECK(rig.families.shares_on(physical, VK_SHARING_MODE_CONCURRENT, 2u, two));
  CHECK(!rig.families.shares_on(physical, VK_SHARING_MODE_CONCURRENT, 2u, far));
  CHECK(!rig.families.shares_on(physical + 1u, VK_SHARING_MODE_CONCURRENT, 2u, two)); }

TEST(vulkan_queue_families, a_barrier_transfers_between_offered_or_special_families_only)
{ Rig rig;
  CHECK(rig.open(Shape().with(graphics, 1u)) == av::Status::ok);
  const VkImageMemoryBarrier kept[3] = {image_transfer(VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED),
                                        image_transfer(VK_QUEUE_FAMILY_EXTERNAL, graphics),
                                        image_transfer(compute, VK_QUEUE_FAMILY_FOREIGN_EXT)};
  CHECK(rig.families.orders(device, 0u, nullptr, 3u, kept));
  const VkImageMemoryBarrier bogus = image_transfer(5u, graphics);
  CHECK(!rig.families.orders(device, 0u, nullptr, 1u, &bogus));
  const VkImageMemoryBarrier same = image_transfer(far_family, far_family);
  CHECK(!rig.families.orders(device, 0u, nullptr, 1u, &same));
  VkBufferMemoryBarrier buffer = {};
  buffer.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  buffer.srcQueueFamilyIndex = graphics;
  buffer.dstQueueFamilyIndex = offered_families;
  CHECK(!rig.families.orders(device, 1u, &buffer, 0u, nullptr));
  buffer.dstQueueFamilyIndex = video;
  CHECK(rig.families.orders(device, 1u, &buffer, 0u, nullptr));
  CHECK(!rig.families.orders(other_device, 0u, nullptr, 0u, nullptr)); }

TEST(vulkan_queue_families, a_sync2_dependency_transfers_between_offered_or_special_families_only)
{ Rig rig;
  CHECK(rig.open(Shape().with(graphics, 1u)) == av::Status::ok);
  VkImageMemoryBarrier2  image = {};
  image.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
  image.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  VkBufferMemoryBarrier2 buffer = {};
  buffer.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
  buffer.srcQueueFamilyIndex = compute;
  buffer.dstQueueFamilyIndex = graphics;
  VkDependencyInfo dependency = {};
  dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  dependency.bufferMemoryBarrierCount = 1u;
  dependency.pBufferMemoryBarriers = &buffer;
  dependency.imageMemoryBarrierCount = 1u;
  dependency.pImageMemoryBarriers = &image;
  CHECK(rig.families.orders(device, dependency));
  image.srcQueueFamilyIndex = 5u;
  CHECK(!rig.families.orders(device, dependency));
  image.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  buffer.dstQueueFamilyIndex = far_family;
  CHECK(!rig.families.orders(device, dependency));
  CHECK(!rig.families.orders(other_device, VkDependencyInfo{})); }

TEST(vulkan_queue_families, what_a_physical_device_offers_is_learnt_again_and_capped_at_the_table)
{ Rig rig;
  VkQueueFamilyProperties many[av::VulkanQueueFamilies::most_families + 2u] = {};
  for (auto &family : many) {
      family.queueFlags = VK_QUEUE_COMPUTE_BIT;
      family.queueCount = 1u;
  }
  CHECK(rig.families.learn(physical, many, av::VulkanQueueFamilies::most_families + 2u) == av::Status::ok);
  CHECK(rig.families.admits(physical, Shape().with(av::VulkanQueueFamilies::most_families - 1u, 1u).create));
  CHECK(!rig.families.admits(physical, Shape().with(av::VulkanQueueFamilies::most_families, 1u).create));
  CHECK(!rig.families.admits(physical, Shape().with(graphics, 2u).create));
  CHECK(rig.families.learn(0u, many, 1u) == av::Status::invalid_parameter);
  CHECK(rig.families.learn(physical, nullptr, 1u) == av::Status::invalid_parameter);
  CHECK(rig.families.learn(physical, nullptr, 0u) == av::Status::ok);
  CHECK(!rig.families.admits(physical, Shape().with(graphics, 1u).create));
  CHECK(rig.families.invariants_hold()); }
