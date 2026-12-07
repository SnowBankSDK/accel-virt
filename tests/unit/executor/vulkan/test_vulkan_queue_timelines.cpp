#include "executor/vulkan/vulkan_queue_timelines.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>

namespace {

struct TimelineDriver {
    std::uint32_t made = 0u;
    std::uint32_t destroyed = 0u;
    std::uint32_t waits = 0u;
    std::uint32_t waited_semaphores = 0u;
    VkResult      wait_result = VK_TIMEOUT;
    std::uint64_t counter = 0u;
};

TimelineDriver driver;

constexpr std::uint64_t device_number = 0x300u;

VkDevice device() { return reinterpret_cast<VkDevice>(static_cast<std::uintptr_t>(device_number)); }

}

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice, const VkSemaphoreCreateInfo *, const VkAllocationCallbacks *,
                                                 VkSemaphore *semaphore)
{
    driver.made++;
    *semaphore = reinterpret_cast<VkSemaphore>(std::uintptr_t{0x8000} + driver.made);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice, VkSemaphore, const VkAllocationCallbacks *)
{
    driver.destroyed++;
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice, const VkSemaphoreWaitInfo *info, uint64_t)
{
    driver.waits++;
    driver.waited_semaphores += info->semaphoreCount;
    return driver.wait_result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetSemaphoreCounterValue(VkDevice, VkSemaphore, uint64_t *value)
{
    *value = driver.counter;
    return VK_SUCCESS;
}

}

namespace {

void issue_on_queues(av::VulkanQueueTimelines &timelines, std::uint32_t queues)
{ for (std::uint32_t at = 0u; at < queues; at++) {
      const std::uint64_t queue = 0x7000u + at;
      VkSemaphore         semaphore = VK_NULL_HANDLE;
      std::uint64_t       value = 0u;
      CHECK(timelines.acquire(device_number, queue, semaphore, value));
      CHECK(timelines.open(at + 1u, device_number) == av::Status::ok);
      CHECK(timelines.commit(at + 1u, queue, value));
  } }

}

TEST(vulkan_queue_timelines, forgetting_a_device_with_many_stalled_queues_waits_once_for_all_of_them_and_leaks_their_semaphores)
{ driver = TimelineDriver{};
  av::MockPlatform         platform;
  av::VulkanQueueTimelines timelines(platform);
  CHECK(timelines.enable(device()) == av::Status::ok);
  issue_on_queues(timelines, 24u);
  timelines.forget(device());
  CHECK_EQ(driver.waits, 1u);
  CHECK_EQ(driver.waited_semaphores, 24u);
  CHECK_EQ(driver.destroyed, 0u);
  CHECK(timelines.invariants_hold()); }

TEST(vulkan_queue_timelines, forgetting_a_device_whose_queues_finish_waits_in_batches_and_destroys_every_semaphore)
{ driver = TimelineDriver{};
  driver.wait_result = VK_SUCCESS;
  av::MockPlatform         platform;
  av::VulkanQueueTimelines timelines(platform);
  CHECK(timelines.enable(device()) == av::Status::ok);
  issue_on_queues(timelines, 40u);
  timelines.forget(device());
  CHECK_EQ(driver.waits, 2u);
  CHECK_EQ(driver.waited_semaphores, 40u);
  CHECK_EQ(driver.destroyed, 40u); }

TEST(vulkan_queue_timelines, forgetting_a_device_whose_queues_were_all_reached_waits_for_nothing)
{ driver = TimelineDriver{};
  av::MockPlatform         platform;
  av::VulkanQueueTimelines timelines(platform);
  CHECK(timelines.enable(device()) == av::Status::ok);
  issue_on_queues(timelines, 3u);
  driver.counter = 1u;
  timelines.poll();
  timelines.forget(device());
  CHECK_EQ(driver.waits, 0u);
  CHECK_EQ(driver.destroyed, 3u); }
