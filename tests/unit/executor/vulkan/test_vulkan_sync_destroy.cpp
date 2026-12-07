#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/vulkan/vk_protocol_ids.h"

#include <vulkan/vulkan.h>

#include <cstdint>

namespace {

constexpr std::uint64_t host_fences = 0x9000u;
constexpr std::uint32_t most_destroys = 8u;

struct SyncDriver {
    VkResult      fence_status = VK_NOT_READY;
    std::uint32_t host_fences_made = 0u;
    std::uint64_t fences_destroyed[most_destroys] = {};
    std::uint32_t fence_destroys = 0u;
    std::uint64_t semaphores_destroyed[most_destroys] = {};
    std::uint32_t semaphore_destroys = 0u;
};

SyncDriver sync;

struct Rig : av::VulkanWireRig {
    Rig() { sync = SyncDriver{}; }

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
{ sync.host_fences_made++;
  *fence = reinterpret_cast<VkFence>(static_cast<std::uintptr_t>(host_fences + sync.host_fences_made));
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice, VkFence fence, const VkAllocationCallbacks *)
{ const std::uint64_t handle = reinterpret_cast<std::uint64_t>(fence);
  if (handle > host_fences) return;
  if (sync.fence_destroys < most_destroys) sync.fences_destroyed[sync.fence_destroys] = handle;
  sync.fence_destroys++; }

VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice, VkSemaphore semaphore, const VkAllocationCallbacks *)
{ if (sync.semaphore_destroys < most_destroys)
      sync.semaphores_destroyed[sync.semaphore_destroys] = reinterpret_cast<std::uint64_t>(semaphore);
  sync.semaphore_destroys++; }

VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice, uint32_t, const VkFence *) { return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence) { return sync.fence_status; }

VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice, uint32_t, const VkFence *, VkBool32, uint64_t)
{ return sync.fence_status == VK_SUCCESS ? VK_SUCCESS : VK_TIMEOUT; }

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue, uint32_t, const VkSubmitInfo *, VkFence) { return VK_SUCCESS; }

}

TEST(vulkan_sync_destroy, a_fence_no_work_is_running_for_is_destroyed_at_once)
{ Rig rig;
  const std::uint64_t fence = rig.fence();
  CHECK(rig.destroy_fence(fence));
  CHECK_EQ(sync.fence_destroys, 1u);
  CHECK_EQ(sync.fences_destroyed[0], fence); }

TEST(vulkan_sync_destroy, a_fence_a_pending_submit_still_signals_is_destroyed_only_once_that_work_is_done)
{ Rig rig;
  const std::uint64_t fence = rig.fence();
  CHECK(rig.submit(rig.queue, 0u, fence));
  CHECK(rig.destroy_fence(fence));
  CHECK_EQ(sync.fence_destroys, 0u);
  const std::uint64_t later = rig.fence();
  CHECK(rig.destroy_fence(later));
  CHECK_EQ(sync.fence_destroys, 0u);
  rig.backend().end_batch();
  sync.fence_status = VK_SUCCESS;
  rig.backend().end_batch();
  const std::uint64_t last = rig.fence();
  CHECK(rig.destroy_fence(last));
  CHECK_EQ(sync.fence_destroys, 3u);
  CHECK_EQ(sync.fences_destroyed[0], fence);
  CHECK_EQ(sync.fences_destroyed[1], later);
  CHECK_EQ(sync.fences_destroyed[2], last); }

TEST(vulkan_sync_destroy, a_semaphore_a_pending_submit_still_signals_is_destroyed_only_once_that_work_is_done)
{ Rig rig;
  const std::uint64_t semaphore = rig.semaphore();
  CHECK(rig.submit(rig.queue, 0u, rig.fence(), nullptr, 0u, &semaphore, 1u));
  CHECK(rig.destroy_semaphore(semaphore));
  CHECK_EQ(sync.semaphore_destroys, 0u);
  rig.backend().end_batch();
  CHECK(rig.destroy_semaphore(rig.semaphore()));
  CHECK_EQ(sync.semaphore_destroys, 0u);
  sync.fence_status = VK_SUCCESS;
  rig.backend().end_batch();
  const std::uint64_t idle = rig.semaphore();
  CHECK(rig.destroy_semaphore(idle));
  CHECK_EQ(sync.semaphore_destroys, 3u);
  CHECK_EQ(sync.semaphores_destroyed[0], semaphore);
  CHECK_EQ(sync.semaphores_destroyed[2], idle); }

TEST(vulkan_sync_destroy, a_semaphore_no_work_is_running_for_is_destroyed_at_once_through_the_backend_too)
{ Rig rig;
  const std::uint64_t semaphore = rig.semaphore();
  rig.backend().on_vkDestroySemaphore(reinterpret_cast<VkDevice>(av::VulkanWireRig::device),
                                      reinterpret_cast<VkSemaphore>(semaphore), nullptr);
  CHECK_EQ(sync.semaphore_destroys, 1u);
  CHECK_EQ(sync.semaphores_destroyed[0], semaphore); }
