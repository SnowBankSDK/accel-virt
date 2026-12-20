#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/vulkan/vk_protocol_ids.h"

#include <vulkan/vulkan.h>

#include <cstdint>

namespace {

constexpr std::uint64_t host_fences = 0x9000u;
constexpr std::uint32_t most_destroys = 8u;
constexpr std::uint32_t most_resets = 24u;

struct SyncDriver {
    VkResult      fence_status = VK_NOT_READY;
    std::uint32_t host_fences_made = 0u;
    std::uint64_t fences_destroyed[most_destroys] = {};
    std::uint32_t fence_destroys = 0u;
    std::uint64_t fences_reset[most_resets] = {};
    std::uint32_t fence_resets = 0u;
    VkResult      reset_result = VK_SUCCESS;
    std::uint64_t semaphores_destroyed[most_destroys] = {};
    std::uint32_t semaphore_destroys = 0u;
};

SyncDriver driver;

struct Rig : av::VulkanWireRig {
    Rig() { driver = SyncDriver{}; }

    bool destroy_fence(std::uint64_t fence)
    {
        av::WireWriter writer = frame();
        writer.write_pod(device);
        writer.write_pod(fence);
        return send(av::vkproto::kCmd_vkDestroyFence, writer);
    }

    bool destroy_semaphore(std::uint64_t semaphore)
    {
        av::WireWriter writer = frame();
        writer.write_pod(device);
        writer.write_pod(semaphore);
        return send(av::vkproto::kCmd_vkDestroySemaphore, writer);
    }
};

}

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice, const VkFenceCreateInfo *, const VkAllocationCallbacks *,
                                             VkFence *fence)
{ driver.host_fences_made++;
  *fence = reinterpret_cast<VkFence>(static_cast<std::uintptr_t>(host_fences + driver.host_fences_made));
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice, VkFence fence, const VkAllocationCallbacks *)
{ const std::uint64_t handle = reinterpret_cast<std::uint64_t>(fence);
  if (handle > host_fences) return;
  if (driver.fence_destroys < most_destroys) driver.fences_destroyed[driver.fence_destroys] = handle;
  driver.fence_destroys++; }

VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice, VkSemaphore semaphore, const VkAllocationCallbacks *)
{ if (driver.semaphore_destroys < most_destroys)
      driver.semaphores_destroyed[driver.semaphore_destroys] = reinterpret_cast<std::uint64_t>(semaphore);
  driver.semaphore_destroys++; }

VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice, uint32_t, const VkFence *fences)
{ const std::uint64_t handle = reinterpret_cast<std::uint64_t>(fences[0]);
  if (handle > host_fences) return VK_SUCCESS;
  if (driver.fence_resets < most_resets) driver.fences_reset[driver.fence_resets] = handle;
  driver.fence_resets++;
  return driver.reset_result; }

VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence) { return driver.fence_status; }

VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice, uint32_t, const VkFence *, VkBool32, uint64_t)
{ return driver.fence_status == VK_SUCCESS ? VK_SUCCESS : VK_TIMEOUT; }

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue, uint32_t, const VkSubmitInfo *, VkFence) { return VK_SUCCESS; }

}

TEST(vulkan_sync_destroy, a_fence_no_work_is_running_for_is_reset_and_kept_at_once)
{ Rig rig;
  const std::uint64_t fence = rig.fence();
  CHECK(rig.destroy_fence(fence));
  CHECK_EQ(driver.fence_resets, 1u);
  CHECK_EQ(driver.fences_reset[0], fence);
  CHECK_EQ(driver.fence_destroys, 0u); }

TEST(vulkan_sync_destroy, a_fence_a_pending_submit_still_signals_is_reset_only_once_that_work_is_done)
{ Rig rig;
  const std::uint64_t fence = rig.fence();
  CHECK(rig.submit(rig.queue, 0u, fence));
  CHECK(rig.destroy_fence(fence));
  CHECK_EQ(driver.fence_resets, 0u);
  const std::uint64_t later = rig.fence();
  CHECK(rig.destroy_fence(later));
  CHECK_EQ(driver.fence_resets, 0u);
  rig.backend().end_batch();
  driver.fence_status = VK_SUCCESS;
  rig.backend().end_batch();
  const std::uint64_t last = rig.fence();
  CHECK(rig.destroy_fence(last));
  CHECK_EQ(driver.fence_resets, 3u);
  CHECK_EQ(driver.fences_reset[0], fence);
  CHECK_EQ(driver.fences_reset[1], later);
  CHECK_EQ(driver.fences_reset[2], last);
  CHECK_EQ(driver.fence_destroys, 0u); }

TEST(vulkan_sync_destroy, the_next_plain_fence_of_the_device_is_the_kept_one_and_the_one_after_is_made_by_the_host)
{ Rig rig;
  const std::uint64_t fence = rig.fence();
  CHECK(rig.destroy_fence(fence));
  const VkDevice device = reinterpret_cast<VkDevice>(av::VulkanWireRig::device);
  const VkFenceCreateInfo plain = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0u};
  VkFence made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateFence(device, &plain, nullptr, &made)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(reinterpret_cast<std::uint64_t>(made), fence);
  CHECK_EQ(driver.host_fences_made, 0u);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateFence(device, &plain, nullptr, &made)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(reinterpret_cast<std::uint64_t>(made), host_fences + 1u);
  CHECK_EQ(driver.host_fences_made, 1u); }

TEST(vulkan_sync_destroy, a_fence_asked_for_signalled_or_with_a_chained_structure_is_made_by_the_host)
{ Rig rig;
  CHECK(rig.destroy_fence(rig.fence()));
  CHECK(rig.destroy_fence(rig.fence()));
  const VkDevice device = reinterpret_cast<VkDevice>(av::VulkanWireRig::device);
  const VkFenceCreateInfo signalled = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT};
  const VkExportFenceCreateInfo exported = {VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO, nullptr,
                                            VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT};
  const VkFenceCreateInfo chained = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, &exported, 0u};
  VkFence made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateFence(device, &signalled, nullptr, &made)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(reinterpret_cast<std::uint64_t>(made), host_fences + 1u);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateFence(device, &chained, nullptr, &made)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(reinterpret_cast<std::uint64_t>(made), host_fences + 2u); }

TEST(vulkan_sync_destroy, a_fence_the_host_could_not_reset_is_destroyed)
{ Rig rig;
  const std::uint64_t fence = rig.fence();
  driver.reset_result = VK_ERROR_DEVICE_LOST;
  CHECK(rig.destroy_fence(fence));
  CHECK_EQ(driver.fence_resets, 1u);
  CHECK_EQ(driver.fence_destroys, 1u);
  CHECK_EQ(driver.fences_destroyed[0], fence); }

TEST(vulkan_sync_destroy, a_device_keeps_sixteen_fences_and_the_seventeenth_is_destroyed)
{ Rig rig;
  std::uint64_t last = 0u;
  for (std::uint32_t made = 0u; made < 17u; made++) {
      last = rig.fence();
      CHECK(rig.destroy_fence(last)); }
  CHECK_EQ(driver.fence_resets, 17u);
  CHECK_EQ(driver.fence_destroys, 1u);
  CHECK_EQ(driver.fences_destroyed[0], last); }

TEST(vulkan_sync_destroy, destroying_the_device_destroys_the_fences_it_kept)
{ Rig rig;
  const std::uint64_t fence = rig.fence();
  const std::uint64_t later = rig.fence();
  CHECK(rig.destroy_fence(fence));
  CHECK(rig.destroy_fence(later));
  CHECK(rig.destroy_device());
  CHECK_EQ(driver.fence_destroys, 2u);
  CHECK_EQ(driver.fences_destroyed[0], later);
  CHECK_EQ(driver.fences_destroyed[1], fence); }

TEST(vulkan_sync_destroy, a_semaphore_a_pending_submit_still_signals_is_destroyed_only_once_that_work_is_done)
{ Rig rig;
  const std::uint64_t semaphore = rig.semaphore();
  CHECK(rig.submit(rig.queue, 0u, rig.fence(), nullptr, 0u, &semaphore, 1u));
  CHECK(rig.destroy_semaphore(semaphore));
  CHECK_EQ(driver.semaphore_destroys, 0u);
  rig.backend().end_batch();
  CHECK(rig.destroy_semaphore(rig.semaphore()));
  CHECK_EQ(driver.semaphore_destroys, 0u);
  driver.fence_status = VK_SUCCESS;
  rig.backend().end_batch();
  const std::uint64_t idle = rig.semaphore();
  CHECK(rig.destroy_semaphore(idle));
  CHECK_EQ(driver.semaphore_destroys, 3u);
  CHECK_EQ(driver.semaphores_destroyed[0], semaphore);
  CHECK_EQ(driver.semaphores_destroyed[2], idle); }

TEST(vulkan_sync_destroy, a_semaphore_no_work_is_running_for_is_destroyed_at_once_through_the_backend_too)
{ Rig rig;
  const std::uint64_t semaphore = rig.semaphore();
  rig.backend().on_vkDestroySemaphore(reinterpret_cast<VkDevice>(av::VulkanWireRig::device),
                                      reinterpret_cast<VkSemaphore>(semaphore), nullptr);
  CHECK_EQ(driver.semaphore_destroys, 1u);
  CHECK_EQ(driver.semaphores_destroyed[0], semaphore); }
