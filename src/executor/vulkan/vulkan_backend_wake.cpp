#include "executor/vulkan/vulkan_backend.hpp"

#include "core/log/driver_log.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/teardown_budget.hpp"
#include "proto/vulkan/fence_wake.hpp"

namespace av {

uint64_t VulkanBackend::bounded(uint64_t timeout) const
{
    AV_SCOPE("VulkanBackend::bounded");
    return timeout < longest_wait_ns ? timeout : longest_wait_ns;
}

VkResult VulkanBackend::on_vkWaitForFences(VkDevice device, uint32_t fenceCount, const VkFence *pFences,
                                           VkBool32 waitAll, uint64_t timeout)
{
    AV_SCOPE("VulkanBackend::on_vkWaitForFences");
    if (!vkproto::FenceWake().arms(timeout))
        return RealVulkanDispatch::on_vkWaitForFences(device, fenceCount, pFences, waitAll, bounded(timeout));
    const VkResult asked = RealVulkanDispatch::on_vkWaitForFences(device, fenceCount, pFences, waitAll, 0u);
    if (asked != VK_TIMEOUT) return asked;
    VulkanFenceWatch::Target targets[VulkanFenceWatch::most_fences] = {};
    bool                     mapped = fenceCount <= VulkanFenceWatch::most_fences;
    for (uint32_t at = 0u; mapped && at < fenceCount; at++) {
        VulkanFenceTargets::Target found = {};
        mapped = fence_targets_.find(pFences[at], found);
        targets[at] = VulkanFenceWatch::Target{found.semaphore_, found.value_};
    }
    return fence_watch_.arm(device, pFences, fenceCount, waitAll, mapped ? targets : nullptr) ? VK_TIMEOUT : VK_NOT_READY;
}

VkResult VulkanBackend::on_vkWaitSemaphores(VkDevice device, const VkSemaphoreWaitInfo *pWaitInfo, uint64_t timeout)
{
    AV_SCOPE("VulkanBackend::on_vkWaitSemaphores");
    return RealVulkanDispatch::on_vkWaitSemaphores(device, pWaitInfo, bounded(timeout));
}

VkResult VulkanBackend::on_vkWaitSemaphoresKHR(VkDevice device, const VkSemaphoreWaitInfo *pWaitInfo, uint64_t timeout)
{
    AV_SCOPE("VulkanBackend::on_vkWaitSemaphoresKHR");
    return RealVulkanDispatch::on_vkWaitSemaphoresKHR(device, pWaitInfo, bounded(timeout));
}

VkResult VulkanBackend::idle_within(uint64_t device)
{
    AV_SCOPE("VulkanBackend::idle_within");
    // The driver's own idle waits have no timeout; every submission holds a mark, so the marks are waited instead.
    TeardownBudget budget(park_clock_, longest_wait_ns);
    if (progress_.drain(device, budget)) return VK_SUCCESS;
    return progress_.lost() ? VK_ERROR_DEVICE_LOST : VK_TIMEOUT;
}

VkResult VulkanBackend::on_vkQueueWaitIdle(VkQueue queue)
{
    AV_SCOPE("VulkanBackend::on_vkQueueWaitIdle");
    return idle_within(handles_.parent_of(reinterpret_cast<uint64_t>(queue)));
}

VkResult VulkanBackend::on_vkDeviceWaitIdle(VkDevice device)
{
    AV_SCOPE("VulkanBackend::on_vkDeviceWaitIdle");
    return idle_within(reinterpret_cast<uint64_t>(device));
}

void VulkanBackend::unstall(VkDevice device)
{
    AV_SCOPE("VulkanBackend::unstall");
    // A queue stalled on a timeline value nobody signals never idles, and a device that never idles is leaked with
    // the GPU's shared slots; once its work had its time, the host signals the values the guest's work waits on.
    const uint64_t number = reinterpret_cast<uint64_t>(device);
    if (!timeline_waits_.awaited(number)) return;
    TeardownBudget budget(park_clock_, longest_wait_ns);
    if (progress_.drain(number, budget)) return;
    const uint32_t signalled = timeline_waits_.release(device);
    if (signalled != 0u)
        lines_.note("a device was destroyed with work waiting on timeline values nobody signalled; signalled", signalled);
}

VkResult VulkanBackend::on_vkCreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo *pCreateInfo,
                                             const VkAllocationCallbacks *, VkSemaphore *pSemaphore)
{
    AV_SCOPE("VulkanBackend::on_vkCreateSemaphore");
    const VkResult made = RealVulkanDispatch::on_vkCreateSemaphore(device, pCreateInfo, nullptr, pSemaphore);
    if (made != VK_SUCCESS) return made;
    const uint64_t semaphore = reinterpret_cast<uint64_t>(*pSemaphore);
    if (timeline_waits_.made(reinterpret_cast<uint64_t>(device), semaphore, pCreateInfo->pNext) == Status::ok)
        return made;
    RealVulkanDispatch::on_vkDestroySemaphore(device, *pSemaphore, nullptr);
    *pSemaphore = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::on_vkCreateFence(VkDevice device, const VkFenceCreateInfo *pCreateInfo,
                                         const VkAllocationCallbacks *, VkFence *pFence)
{
    AV_SCOPE("VulkanBackend::on_vkCreateFence");
    const bool plain = pCreateInfo->pNext == nullptr && pCreateInfo->flags == 0u;
    const uint64_t spare = plain ? spare_fences_.take(reinterpret_cast<uint64_t>(device)) : 0u;
    if (spare == 0u) return RealVulkanDispatch::on_vkCreateFence(device, pCreateInfo, nullptr, pFence);
    *pFence = reinterpret_cast<VkFence>(spare);
    return VK_SUCCESS;
}

void VulkanBackend::end_fence(VkDevice device, VkFence fence)
{
    AV_SCOPE("VulkanBackend::end_fence");
    if (RealVulkanDispatch::on_vkResetFences(device, 1u, &fence) == VK_SUCCESS &&
        spare_fences_.keep(reinterpret_cast<uint64_t>(device), reinterpret_cast<uint64_t>(fence)))
        return;
    RealVulkanDispatch::on_vkDestroyFence(device, fence, nullptr);
}

void VulkanBackend::end_spare_fences(VkDevice device)
{
    AV_SCOPE("VulkanBackend::end_spare_fences");
    for (uint64_t spare = spare_fences_.take(reinterpret_cast<uint64_t>(device)); spare != 0u;
         spare = spare_fences_.take(reinterpret_cast<uint64_t>(device)))
        RealVulkanDispatch::on_vkDestroyFence(device, reinterpret_cast<VkFence>(spare), nullptr);
}

// A leaked device is never destroyed, so neither are the fences kept for it; they only leave the table.
void VulkanBackend::forget_spare_fences(VkDevice device)
{
    AV_SCOPE("VulkanBackend::forget_spare_fences");
    while (spare_fences_.take(reinterpret_cast<uint64_t>(device)) != 0u) {}
}

void VulkanBackend::on_vkDestroyFence(VkDevice device, VkFence fence, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyFence");
    if (fence_watch_.armed() != 0u) fence_watch_.settle();
    fence_targets_.forget(fence);
    guard_.destroy(VulkanDestroyKind::fence, reinterpret_cast<uint64_t>(device), 0u,
                   reinterpret_cast<uint64_t>(fence));
}

void VulkanBackend::on_vkDestroySemaphore(VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroySemaphore");
    guard_.destroy(VulkanDestroyKind::semaphore, reinterpret_cast<uint64_t>(device), 0u,
                   reinterpret_cast<uint64_t>(semaphore));
}

VkResult VulkanBackend::on_vkResetFences(VkDevice device, uint32_t fenceCount, const VkFence *pFences)
{
    AV_SCOPE("VulkanBackend::on_vkResetFences");
    if (fence_watch_.armed() != 0u) fence_watch_.settle();
    for (uint32_t at = 0u; at < fenceCount; at++) fence_targets_.forget(pFences[at]);
    return RealVulkanDispatch::on_vkResetFences(device, fenceCount, pFences);
}

}
