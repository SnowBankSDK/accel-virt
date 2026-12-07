#include "executor/vulkan/vulkan_timeline_waits.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>

namespace {

constexpr std::uint64_t device = 0x100u;
constexpr std::uint64_t other_device = 0x200u;
constexpr std::uint32_t most_semaphores = 8u;

struct CounterDriver {
    std::uint64_t counters[most_semaphores] = {};
    std::uint64_t signalled[most_semaphores] = {};
    std::uint32_t signals = 0u;
    VkResult      read_result = VK_SUCCESS;
};

CounterDriver counters;

VkSemaphore semaphore_at(std::uint32_t index)
{ return reinterpret_cast<VkSemaphore>(static_cast<std::uintptr_t>(0x1000u + index)); }

std::uint32_t index_of(VkSemaphore semaphore)
{ return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(semaphore) - 0x1000u); }

std::uint64_t number(VkSemaphore semaphore) { return reinterpret_cast<std::uint64_t>(semaphore); }

VkDevice device_of(std::uint64_t raw) { return reinterpret_cast<VkDevice>(raw); }

const VkSemaphoreTypeCreateInfo timeline_type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr,
                                                 VK_SEMAPHORE_TYPE_TIMELINE, 0u};
const VkSemaphoreTypeCreateInfo binary_type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr,
                                               VK_SEMAPHORE_TYPE_BINARY, 0u};

struct Rig {
    Rig() { counters = CounterDriver{}; }

    void wait(VkSemaphore semaphore, std::uint64_t value)
    { const VkTimelineSemaphoreSubmitInfo values = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, nullptr, 1u, &value,
                                                    0u, nullptr};
      VkSubmitInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
      info.pNext = &values;
      info.waitSemaphoreCount = 1u;
      info.pWaitSemaphores = &semaphore;
      waits.waited(&info, 1u); }

    void wait2(VkSemaphore semaphore, std::uint64_t value)
    { VkSemaphoreSubmitInfo wait = {};
      wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
      wait.semaphore = semaphore;
      wait.value = value;
      VkSubmitInfo2 info = {};
      info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
      info.waitSemaphoreInfoCount = 1u;
      info.pWaitSemaphoreInfos = &wait;
      waits.waited(&info, 1u); }

    av::FailingBlocks        blocks;
    av::VulkanTimelineWaits waits{blocks};
};

}

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkGetSemaphoreCounterValue(VkDevice, VkSemaphore semaphore, uint64_t *value)
{ *value = counters.counters[index_of(semaphore)];
  return counters.read_result; }

VKAPI_ATTR VkResult VKAPI_CALL vkSignalSemaphore(VkDevice, const VkSemaphoreSignalInfo *info)
{ counters.signals++;
  counters.signalled[index_of(info->semaphore)] = info->value;
  counters.counters[index_of(info->semaphore)] = info->value;
  return VK_SUCCESS; }

}

TEST(vulkan_timeline_waits, only_timeline_semaphores_are_kept_and_only_the_highest_value_waited_on_each)
{ Rig rig;
  CHECK(rig.waits.made(device, number(semaphore_at(0u)), &timeline_type) == av::Status::ok);
  CHECK(rig.waits.made(device, number(semaphore_at(1u)), &binary_type) == av::Status::ok);
  CHECK(rig.waits.made(device, number(semaphore_at(2u)), nullptr) == av::Status::ok);
  CHECK_EQ(rig.waits.count(), 1u);
  CHECK(!rig.waits.awaited(device));
  rig.wait(semaphore_at(0u), 9u);
  rig.wait2(semaphore_at(0u), 4u);
  rig.wait(semaphore_at(1u), 50u);
  CHECK(rig.waits.awaited(device));
  CHECK(!rig.waits.awaited(other_device));
  CHECK_EQ(rig.waits.release(device_of(device)), 1u);
  CHECK_EQ(counters.signalled[0], 9u);
  CHECK_EQ(counters.signals, 1u);
  CHECK(rig.waits.invariants_hold()); }

TEST(vulkan_timeline_waits, a_second_style_wait_raises_the_value_and_a_value_already_reached_is_not_signalled_again)
{ Rig rig;
  CHECK(rig.waits.made(device, number(semaphore_at(0u)), &timeline_type) == av::Status::ok);
  CHECK(rig.waits.made(device, number(semaphore_at(1u)), &timeline_type) == av::Status::ok);
  rig.wait2(semaphore_at(0u), 12u);
  rig.wait2(semaphore_at(1u), 3u);
  counters.counters[1] = 3u;
  CHECK_EQ(rig.waits.release(device_of(device)), 1u);
  CHECK_EQ(counters.signalled[0], 12u);
  CHECK_EQ(counters.signalled[1], 0u);
  CHECK_EQ(rig.waits.release(device_of(device)), 0u); }

TEST(vulkan_timeline_waits, a_counter_the_driver_cannot_read_is_left_alone)
{ Rig rig;
  CHECK(rig.waits.made(device, number(semaphore_at(0u)), &timeline_type) == av::Status::ok);
  rig.wait(semaphore_at(0u), 2u);
  counters.read_result = VK_ERROR_DEVICE_LOST;
  CHECK_EQ(rig.waits.release(device_of(device)), 0u);
  CHECK_EQ(counters.signals, 0u); }

TEST(vulkan_timeline_waits, a_wait_with_fewer_values_than_semaphores_raises_only_the_valued_ones)
{ Rig rig;
  CHECK(rig.waits.made(device, number(semaphore_at(0u)), &timeline_type) == av::Status::ok);
  CHECK(rig.waits.made(device, number(semaphore_at(1u)), &timeline_type) == av::Status::ok);
  const VkSemaphore   listed[2] = {semaphore_at(0u), semaphore_at(1u)};
  const std::uint64_t value = 6u;
  const VkTimelineSemaphoreSubmitInfo values = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, nullptr, 1u, &value, 0u,
                                                nullptr};
  VkSubmitInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  info.pNext = &values;
  info.waitSemaphoreCount = 2u;
  info.pWaitSemaphores = listed;
  rig.waits.waited(&info, 1u);
  VkSubmitInfo bare = info;
  bare.pNext = nullptr;
  rig.waits.waited(&bare, 1u);
  CHECK_EQ(rig.waits.release(device_of(device)), 1u);
  CHECK_EQ(counters.signalled[0], 6u);
  CHECK_EQ(counters.signalled[1], 0u); }

TEST(vulkan_timeline_waits, a_sparse_binding_raises_the_values_it_waits_on_and_one_without_values_raises_none)
{ Rig rig;
  CHECK(rig.waits.made(device, number(semaphore_at(0u)), &timeline_type) == av::Status::ok);
  CHECK(rig.waits.made(device, number(semaphore_at(1u)), &timeline_type) == av::Status::ok);
  CHECK(rig.waits.made(device, number(semaphore_at(2u)), &binary_type) == av::Status::ok);
  const VkSemaphore   listed[3] = {semaphore_at(0u), semaphore_at(1u), semaphore_at(2u)};
  const std::uint64_t values_waited[2] = {8u, 0u};
  const VkTimelineSemaphoreSubmitInfo values = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, nullptr, 2u,
                                                values_waited, 0u, nullptr};
  VkBindSparseInfo bind = {};
  bind.sType = VK_STRUCTURE_TYPE_BIND_SPARSE_INFO;
  bind.waitSemaphoreCount = 3u;
  bind.pWaitSemaphores = listed;
  rig.waits.waited(&bind, 1u);
  CHECK(!rig.waits.awaited(device));
  bind.pNext = &values;
  rig.waits.waited(&bind, 1u);
  CHECK(rig.waits.awaited(device));
  CHECK_EQ(rig.waits.release(device_of(device)), 1u);
  CHECK_EQ(counters.signalled[0], 8u);
  CHECK_EQ(counters.signalled[1], 0u);
  CHECK_EQ(counters.signalled[2], 0u); }

TEST(vulkan_timeline_waits, forgetting_a_semaphore_or_its_device_drops_it_and_clearing_drops_all)
{ Rig rig;
  CHECK(rig.waits.made(device, number(semaphore_at(0u)), &timeline_type) == av::Status::ok);
  CHECK(rig.waits.made(device, number(semaphore_at(1u)), &timeline_type) == av::Status::ok);
  CHECK(rig.waits.made(other_device, number(semaphore_at(2u)), &timeline_type) == av::Status::ok);
  rig.wait(semaphore_at(0u), 1u);
  rig.waits.forget(number(semaphore_at(0u)));
  CHECK(!rig.waits.awaited(device));
  CHECK_EQ(rig.waits.count(), 2u);
  rig.waits.forget_device(device);
  CHECK_EQ(rig.waits.count(), 1u);
  rig.waits.clear();
  CHECK_EQ(rig.waits.count(), 0u);
  CHECK(rig.waits.invariants_hold()); }

TEST(vulkan_timeline_waits, a_semaphore_that_cannot_be_recorded_is_refused)
{ Rig rig;
  rig.blocks.fail_from(1u);
  CHECK(rig.waits.made(device, number(semaphore_at(0u)), &timeline_type) != av::Status::ok);
  CHECK(rig.waits.made(0u, number(semaphore_at(0u)), &timeline_type) == av::Status::ok);
  CHECK_EQ(rig.waits.count(), 0u); }
