#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/vulkan/vk_protocol_ids.h"
#include "proto/generated/vulkan/vk_serialize.h"
#include "proto/vulkan/fence_wake.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>

namespace {

constexpr std::uint64_t forever = ~std::uint64_t{0};

struct WaitDriver {
    VkResult      fence_status = VK_NOT_READY;
    VkResult      fence_wait = VK_TIMEOUT;
    VkResult      semaphore_wait = VK_TIMEOUT;
    std::uint32_t fence_waits = 0u;
    std::uint32_t semaphore_waits = 0u;
    std::uint64_t first_fence_timeout = 0u;
    std::uint64_t longest_fence_timeout = 0u;
    std::uint64_t longest_semaphore_timeout = 0u;
    std::uint32_t driver_idles = 0u;
    std::uint32_t fences_made = 0u;
    std::uint32_t submits = 0u;
};

WaitDriver waits;

struct Rig : av::VulkanWireRig {
    Rig() { waits = WaitDriver{}; }

    bool wait_fences(std::uint64_t fence, std::uint64_t timeout)
    {
        av::WireWriter writer = frame();
        writer.write_pod(device);
        writer.write_pod<std::uint32_t>(1u);
        writer.write_pod(fence);
        writer.write_pod<VkBool32>(VK_TRUE);
        writer.write_pod(timeout);
        return send(av::vkproto::kCmd_vkWaitForFences, writer);
    }

    bool wait_semaphores(std::uint32_t command, std::uint64_t semaphore, std::uint64_t timeout)
    {
        av::WireWriter writer = frame();
        writer.write_pod(device);
        const VkSemaphore handle = reinterpret_cast<VkSemaphore>(semaphore);
        const std::uint64_t value = 1u;
        VkSemaphoreWaitInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
        info.semaphoreCount = 1u;
        info.pSemaphores = &handle;
        info.pValues = &value;
        av::vkproto::serialize_VkSemaphoreWaitInfo(writer, identity(), info);
        writer.write_pod(timeout);
        return send(command, writer);
    }

    bool queue_idle(std::uint64_t on_queue)
    {
        av::WireWriter writer = frame();
        writer.write_pod(on_queue);
        return send(av::vkproto::kCmd_vkQueueWaitIdle, writer);
    }

    bool device_idle()
    {
        av::WireWriter writer = frame();
        writer.write_pod(device);
        return send(av::vkproto::kCmd_vkDeviceWaitIdle, writer);
    }
};

}

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice, const VkFenceCreateInfo *, const VkAllocationCallbacks *,
                                             VkFence *fence)
{ waits.fences_made++;
  *fence = reinterpret_cast<VkFence>(static_cast<std::uintptr_t>(0x9000u + waits.fences_made));
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice, VkFence, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice, uint32_t, const VkFence *) { return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence) { return waits.fence_status; }

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue, uint32_t, const VkSubmitInfo *, VkFence)
{ waits.submits++;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice, uint32_t, const VkFence *, VkBool32, uint64_t timeout)
{ if (waits.fence_waits == 0u) waits.first_fence_timeout = timeout;
  waits.fence_waits++;
  if (timeout > waits.longest_fence_timeout) waits.longest_fence_timeout = timeout;
  return waits.fence_wait; }

VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice, const VkSemaphoreWaitInfo *, uint64_t timeout)
{ waits.semaphore_waits++;
  if (timeout > waits.longest_semaphore_timeout) waits.longest_semaphore_timeout = timeout;
  return waits.semaphore_wait; }

VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue)
{ waits.driver_idles++;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice)
{ waits.driver_idles++;
  return VK_SUCCESS; }

}

TEST(vulkan_backend_waits, a_fence_wait_the_guest_asks_forever_reaches_the_driver_bounded)
{ Rig rig;
  CHECK(rig.wait_fences(rig.fence(), forever));
  CHECK_EQ(waits.fence_waits, 1u);
  CHECK_EQ(waits.longest_fence_timeout, av::VulkanBackend::longest_wait_ns);
  CHECK_EQ(rig.result(), VK_TIMEOUT); }

TEST(vulkan_backend_waits, a_fence_wait_just_past_the_bound_is_cut_to_it_and_one_inside_it_is_kept)
{ Rig rig;
  const std::uint64_t fence = rig.fence();
  CHECK(rig.wait_fences(fence, av::VulkanBackend::longest_wait_ns + 1u));
  CHECK_EQ(waits.longest_fence_timeout, av::VulkanBackend::longest_wait_ns);
  waits = WaitDriver{};
  CHECK(rig.wait_fences(fence, av::VulkanBackend::longest_wait_ns - 1u));
  CHECK_EQ(waits.longest_fence_timeout, av::VulkanBackend::longest_wait_ns - 1u); }

TEST(vulkan_backend_waits, the_stock_icd_s_sentinel_still_asks_the_driver_without_waiting)
{ Rig rig;
  CHECK(rig.wait_fences(rig.fence(), av::vkproto::FenceWake().arm_timeout()));
  CHECK_EQ(waits.fence_waits, 1u);
  CHECK_EQ(waits.first_fence_timeout, 0u);
  CHECK_EQ(rig.result(), VK_NOT_READY); }

TEST(vulkan_backend_waits, a_semaphore_wait_the_guest_asks_forever_reaches_the_driver_bounded_in_both_spellings)
{ Rig rig;
  const std::uint64_t semaphore = rig.semaphore();
  CHECK(rig.wait_semaphores(av::vkproto::kCmd_vkWaitSemaphores, semaphore, forever));
  CHECK_EQ(waits.semaphore_waits, 1u);
  CHECK_EQ(waits.longest_semaphore_timeout, av::VulkanBackend::longest_wait_ns);
  CHECK_EQ(rig.result(), VK_TIMEOUT);
  waits = WaitDriver{};
  CHECK_EQ(static_cast<int>(rig.backend().on_vkWaitSemaphoresKHR(reinterpret_cast<VkDevice>(av::VulkanWireRig::device),
                                                                 nullptr, forever)),
           static_cast<int>(VK_TIMEOUT));
  CHECK_EQ(waits.longest_semaphore_timeout, av::VulkanBackend::longest_wait_ns); }

TEST(vulkan_backend_waits, the_stock_icd_s_semaphore_slice_reaches_the_driver_unchanged)
{ Rig rig;
  waits.semaphore_wait = VK_SUCCESS;
  CHECK(rig.wait_semaphores(av::vkproto::kCmd_vkWaitSemaphores, rig.semaphore(), av::VulkanBackend::longest_wait_ns));
  CHECK_EQ(waits.longest_semaphore_timeout, av::VulkanBackend::longest_wait_ns);
  CHECK_EQ(rig.result(), VK_SUCCESS); }

TEST(vulkan_backend_waits, a_queue_idle_wait_on_work_that_never_ends_answers_timeout_within_the_bound)
{ Rig rig;
  CHECK(rig.submit(rig.queue, 0u, rig.fence()));
  CHECK(rig.queue_idle(rig.queue));
  CHECK_EQ(rig.result(), VK_TIMEOUT);
  CHECK_EQ(waits.driver_idles, 0u);
  CHECK(waits.fence_waits >= 1u);
  CHECK(waits.longest_fence_timeout <= av::VulkanBackend::longest_wait_ns);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_backend_waits, a_device_idle_wait_on_work_that_never_ends_answers_timeout_within_the_bound)
{ Rig rig;
  CHECK(rig.submit(rig.queue, 0u, rig.fence()));
  CHECK(rig.device_idle());
  CHECK_EQ(rig.result(), VK_TIMEOUT);
  CHECK_EQ(waits.driver_idles, 0u);
  CHECK(waits.longest_fence_timeout <= av::VulkanBackend::longest_wait_ns); }

TEST(vulkan_backend_waits, an_idle_wait_on_work_that_ends_answers_success)
{ Rig rig;
  CHECK(rig.submit(rig.queue, 0u, rig.fence()));
  waits.fence_wait = VK_SUCCESS;
  CHECK(rig.queue_idle(rig.other_queue));
  CHECK_EQ(rig.result(), VK_SUCCESS);
  CHECK(rig.device_idle());
  CHECK_EQ(rig.result(), VK_SUCCESS);
  CHECK_EQ(waits.driver_idles, 0u); }

TEST(vulkan_backend_waits, an_idle_wait_with_nothing_submitted_answers_success_without_asking_the_driver)
{ Rig rig;
  CHECK(rig.queue_idle(rig.queue));
  CHECK_EQ(rig.result(), VK_SUCCESS);
  CHECK_EQ(waits.fence_waits, 0u);
  CHECK_EQ(waits.driver_idles, 0u); }

TEST(vulkan_backend_waits, an_idle_wait_on_a_lost_device_answers_device_lost)
{ Rig rig;
  CHECK(rig.submit(rig.queue, 0u, rig.fence()));
  waits.fence_wait = VK_ERROR_DEVICE_LOST;
  CHECK(rig.device_idle());
  CHECK_EQ(rig.result(), VK_ERROR_DEVICE_LOST);
  CHECK(rig.backend().lost()); }

TEST(vulkan_backend_waits, the_backend_s_own_entries_bound_the_same_waits_the_wire_reaches)
{ Rig rig;
  const VkDevice device = reinterpret_cast<VkDevice>(av::VulkanWireRig::device);
  CHECK(rig.submit(rig.queue, 0u, rig.fence()));
  CHECK_EQ(static_cast<int>(rig.backend().on_vkQueueWaitIdle(reinterpret_cast<VkQueue>(av::VulkanWireRig::queue))),
           static_cast<int>(VK_TIMEOUT));
  CHECK_EQ(static_cast<int>(rig.backend().on_vkDeviceWaitIdle(device)), static_cast<int>(VK_TIMEOUT));
  CHECK_EQ(static_cast<int>(rig.backend().on_vkWaitSemaphores(device, nullptr, forever)), static_cast<int>(VK_TIMEOUT));
  CHECK_EQ(waits.driver_idles, 0u);
  CHECK(waits.longest_fence_timeout <= av::VulkanBackend::longest_wait_ns);
  CHECK_EQ(waits.longest_semaphore_timeout, av::VulkanBackend::longest_wait_ns); }
