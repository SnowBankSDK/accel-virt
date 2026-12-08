#include "executor/vulkan/vulkan_backend.hpp"

#include "core/log/driver_log.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/vulkan/vulkan_submit_set.hpp"
#include "proto/generated/vulkan/vk_dispatch_server.h"
#include "proto/wire/wire_arena.hpp"
#include "proto/wire/wire_writer.hpp"

namespace av {

namespace {

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

constexpr const char *submitted_elsewhere = "a command buffer was submitted to a queue of another family than its pool's";
constexpr const char *transfer_unoffered = "a barrier names a queue family its physical device does not offer";

}

bool VulkanBackend::event_unset(uint64_t device, uint64_t event)
{
    AV_SCOPE("VulkanBackend::event_unset");
    return RealVulkanDispatch::on_vkGetEventStatus(reinterpret_cast<VkDevice>(device),
                                                   reinterpret_cast<VkEvent>(event)) == VK_EVENT_RESET;
}

bool VulkanBackend::replay(uint32_t command, const uint8_t *frame, size_t bytes)
{
    AV_SCOPE("VulkanBackend::replay");
    WireReader reader(frame, bytes);
    WireWriter reply(nullptr, 0u);
    WireArena  arena(nullptr, 0u);
    arena.overflow_into(blocks_);
    const uint64_t kept = parent_;
    replaying_ = true;
    // Only a submission that reached the driver writes its answer here; one that stopped before it stays a failure.
    last_submit_ = VK_ERROR_UNKNOWN;
    guard_.begin_frame(false);
    begin_command();
    const bool decoded = vkproto::dispatch_command(*this, command, reader, reply, arena);
    replaying_ = false;
    parent_ = kept;
    if (decoded && last_submit_ == VK_SUCCESS) return true;
    lines_.note("a parked submission failed when it was sent at last, result", static_cast<uint32_t>(last_submit_));
    return false;
}

void VulkanBackend::release_mark(uint64_t mark)
{
    AV_SCOPE("VulkanBackend::release_mark");
    guard_.cancel(mark);
}

void VulkanBackend::lose()
{
    AV_SCOPE("VulkanBackend::lose");
    lines_.write("a parked submission waited too long for its event or could not be sent; the device is lost");
    lost_ = true;
}

Status VulkanBackend::gather(const VkSubmitInfo *submits, uint32_t count, VulkanSubmitSet &set) const
{
    AV_SCOPE("VulkanBackend::gather");
    Status gathered = Status::ok;
    for (uint32_t at = 0u; at < count && gathered == Status::ok; at++) {
        const VkSubmitInfo &submit = submits[at];
        for (uint32_t index = 0u; index < submit.waitSemaphoreCount && gathered == Status::ok; index++)
            gathered = set.add_wait(number(submit.pWaitSemaphores[index]));
        for (uint32_t index = 0u; index < submit.signalSemaphoreCount && gathered == Status::ok; index++)
            gathered = set.add_signal(number(submit.pSignalSemaphores[index]));
        for (uint32_t index = 0u; index < submit.commandBufferCount && gathered == Status::ok; index++)
            host_waits_.each(number(submit.pCommandBuffers[index]), [&](uint64_t event) {
                if (gathered == Status::ok) gathered = set.add_event(event);
            });
    }
    return gathered;
}

Status VulkanBackend::gather(const VkSubmitInfo2 *submits, uint32_t count, VulkanSubmitSet &set) const
{
    AV_SCOPE("VulkanBackend::gather");
    Status gathered = Status::ok;
    for (uint32_t at = 0u; at < count && gathered == Status::ok; at++) {
        const VkSubmitInfo2 &submit = submits[at];
        for (uint32_t index = 0u; index < submit.waitSemaphoreInfoCount && gathered == Status::ok; index++)
            gathered = set.add_wait(number(submit.pWaitSemaphoreInfos[index].semaphore));
        for (uint32_t index = 0u; index < submit.signalSemaphoreInfoCount && gathered == Status::ok; index++)
            gathered = set.add_signal(number(submit.pSignalSemaphoreInfos[index].semaphore));
        for (uint32_t index = 0u; index < submit.commandBufferInfoCount && gathered == Status::ok; index++)
            host_waits_.each(number(submit.pCommandBufferInfos[index].commandBuffer), [&](uint64_t event) {
                if (gathered == Status::ok) gathered = set.add_event(event);
            });
    }
    return gathered;
}

Status VulkanBackend::gather(const VkBindSparseInfo *binds, uint32_t count, VulkanSubmitSet &set) const
{
    AV_SCOPE("VulkanBackend::gather");
    Status gathered = Status::ok;
    for (uint32_t at = 0u; at < count && gathered == Status::ok; at++) {
        const VkBindSparseInfo &bind = binds[at];
        for (uint32_t index = 0u; index < bind.waitSemaphoreCount && gathered == Status::ok; index++)
            gathered = set.add_wait(number(bind.pWaitSemaphores[index]));
        for (uint32_t index = 0u; index < bind.signalSemaphoreCount && gathered == Status::ok; index++)
            gathered = set.add_signal(number(bind.pSignalSemaphores[index]));
    }
    return gathered;
}

bool VulkanBackend::events_unset(uint64_t device, const VulkanSubmitSet &set)
{
    AV_SCOPE("VulkanBackend::events_unset");
    for (uint32_t index = 0u; index < set.event_count(); index++)
        if (event_unset(device, set.events()[index])) return true;
    return false;
}

template <typename Submit>
VulkanBackend::Hold VulkanBackend::hold_back(VkQueue queue, uint64_t device, uint64_t mark, const Submit *submits,
                                             uint32_t count)
{
    AV_SCOPE("VulkanBackend::hold_back");
    if (replaying_ || !framed_ || (!parked_.pending() && !host_waits_.any())) return Hold::proceed;
    VulkanSubmitSet set(blocks_);
    if (gather(submits, count, set) != Status::ok) return Hold::proceed;
    if (!parked_.behind(number(queue), set.waits(), set.wait_count()) && !events_unset(device, set))
        return Hold::proceed;
    const VulkanParkedSubmits::Request request{number(queue), device, mark, frame_command_, &frame_, &set};
    if (parked_.park(request) != Status::ok) {
        lost_ = true;
        return Hold::refused;
    }
    if constexpr (!__is_same(Submit, VkBindSparseInfo)) guard_.held(mark, device, submits, count);
    return Hold::parked;
}

template <typename Submit>
bool VulkanBackend::stamp(VkQueue queue, uint64_t device, const Submit *submits, uint32_t count, Stamp<Submit> &out)
{
    AV_SCOPE("VulkanBackend::stamp");
    out = Stamp<Submit>{submits, count, VK_NULL_HANDLE, 0u};
    if (!guard_.timelined(device)) return true;
    if (!guard_.timeline(device, number(queue), out.semaphore_, out.value_)) return false;
    out.sent_ = timeline_submit_.append(submits, count, out.semaphore_, out.value_, out.count_);
    return out.sent_ != nullptr;
}

bool VulkanBackend::runs_on(VkQueue queue, const VkSubmitInfo *submits, uint32_t count)
{
    AV_SCOPE("VulkanBackend::runs_on");
    for (uint32_t at = 0u; at < count; at++)
        for (uint32_t index = 0u; index < submits[at].commandBufferCount; index++)
            if (!families_.runs_on(handles_.parent_of(number(submits[at].pCommandBuffers[index])), number(queue)))
                return refuse_families(submitted_elsewhere);
    return true;
}

bool VulkanBackend::runs_on(VkQueue queue, const VkSubmitInfo2 *submits, uint32_t count)
{
    AV_SCOPE("VulkanBackend::runs_on");
    for (uint32_t at = 0u; at < count; at++)
        for (uint32_t index = 0u; index < submits[at].commandBufferInfoCount; index++)
            if (!families_.runs_on(handles_.parent_of(number(submits[at].pCommandBufferInfos[index].commandBuffer)),
                                   number(queue)))
                return refuse_families(submitted_elsewhere);
    return true;
}

void VulkanBackend::note_fence(VkFence fence, VkSemaphore semaphore, uint64_t value)
{
    AV_SCOPE("VulkanBackend::note_fence");
    if (fence != VK_NULL_HANDLE && value != 0u) fence_targets_.note(fence, semaphore, value);
}

VkResult VulkanBackend::on_vkQueueSubmit(VkQueue queue, uint32_t submitCount, const VkSubmitInfo *pSubmits,
                                         VkFence fence)
{
    AV_SCOPE("VulkanBackend::on_vkQueueSubmit");
    if (!runs_on(queue, pSubmits, submitCount)) return VK_ERROR_DEVICE_LOST;
    const uint64_t device = handles_.parent_of(number(queue));
    const uint64_t mark = guard_.reserve(device);
    if (mark == 0u) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const Hold hold = hold_back(queue, device, mark, pSubmits, submitCount);
    if (hold != Hold::proceed) {
        if (hold == Hold::parked) return VK_SUCCESS;
        guard_.cancel(mark);
        return VK_ERROR_DEVICE_LOST;
    }
    Stamp<VkSubmitInfo> sent;
    if (!stamp(queue, device, pSubmits, submitCount, sent)) {
        guard_.cancel(mark);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    const VkResult result = timing_.enabled() ? timing_.submit(queue, sent.count_, sent.sent_, fence)
                                              : RealVulkanDispatch::on_vkQueueSubmit(queue, sent.count_, sent.sent_, fence);
    last_submit_ = result;
    if (result != VK_SUCCESS) {
        guard_.cancel(mark);
        return result;
    }
    guard_.submitted(mark, device, number(queue), pSubmits, submitCount, sent.value_);
    timeline_waits_.waited(pSubmits, submitCount);
    note_fence(fence, sent.semaphore_, sent.value_);
    pace_window(mark, device);
    return result;
}

VkResult VulkanBackend::on_vkQueueSubmit2(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2 *pSubmits,
                                          VkFence fence)
{
    AV_SCOPE("VulkanBackend::on_vkQueueSubmit2");
    if (!runs_on(queue, pSubmits, submitCount)) return VK_ERROR_DEVICE_LOST;
    const uint64_t device = handles_.parent_of(number(queue));
    const uint64_t mark = guard_.reserve(device);
    if (mark == 0u) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const Hold hold = hold_back(queue, device, mark, pSubmits, submitCount);
    if (hold != Hold::proceed) {
        if (hold == Hold::parked) return VK_SUCCESS;
        guard_.cancel(mark);
        return VK_ERROR_DEVICE_LOST;
    }
    Stamp<VkSubmitInfo2> sent;
    if (!stamp(queue, device, pSubmits, submitCount, sent)) {
        guard_.cancel(mark);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    const VkResult result = RealVulkanDispatch::on_vkQueueSubmit2(queue, sent.count_, sent.sent_, fence);
    last_submit_ = result;
    if (result != VK_SUCCESS) {
        guard_.cancel(mark);
        return result;
    }
    guard_.submitted(mark, device, number(queue), pSubmits, submitCount, sent.value_);
    timeline_waits_.waited(pSubmits, submitCount);
    note_fence(fence, sent.semaphore_, sent.value_);
    pace_window(mark, device);
    return result;
}

VkResult VulkanBackend::on_vkQueueSubmit2KHR(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2 *pSubmits,
                                             VkFence fence)
{
    AV_SCOPE("VulkanBackend::on_vkQueueSubmit2KHR");
    if (!runs_on(queue, pSubmits, submitCount)) return VK_ERROR_DEVICE_LOST;
    const uint64_t device = handles_.parent_of(number(queue));
    const uint64_t mark = guard_.reserve(device);
    if (mark == 0u) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const Hold hold = hold_back(queue, device, mark, pSubmits, submitCount);
    if (hold != Hold::proceed) {
        if (hold == Hold::parked) return VK_SUCCESS;
        guard_.cancel(mark);
        return VK_ERROR_DEVICE_LOST;
    }
    Stamp<VkSubmitInfo2> sent;
    if (!stamp(queue, device, pSubmits, submitCount, sent)) {
        guard_.cancel(mark);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    const VkResult result = RealVulkanDispatch::on_vkQueueSubmit2KHR(queue, sent.count_, sent.sent_, fence);
    last_submit_ = result;
    if (result != VK_SUCCESS) {
        guard_.cancel(mark);
        return result;
    }
    guard_.submitted(mark, device, number(queue), pSubmits, submitCount, sent.value_);
    timeline_waits_.waited(pSubmits, submitCount);
    note_fence(fence, sent.semaphore_, sent.value_);
    pace_window(mark, device);
    return result;
}

VkResult VulkanBackend::on_vkQueueBindSparse(VkQueue queue, uint32_t bindInfoCount, const VkBindSparseInfo *pBindInfo,
                                             VkFence fence)
{
    AV_SCOPE("VulkanBackend::on_vkQueueBindSparse");
    const uint64_t device = handles_.parent_of(number(queue));
    const VkDevice owner = reinterpret_cast<VkDevice>(device);
    if (!sparse_admitted(owner, pBindInfo, bindInfoCount)) return VK_ERROR_DEVICE_LOST;
    if (!sparse_held(owner, pBindInfo, bindInfoCount)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const uint64_t mark = guard_.reserve(device);
    if (mark == 0u) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const Hold hold = hold_back(queue, device, mark, pBindInfo, bindInfoCount);
    if (hold != Hold::proceed) {
        if (hold == Hold::parked) return VK_SUCCESS;
        guard_.cancel(mark);
        return VK_ERROR_DEVICE_LOST;
    }
    Stamp<VkBindSparseInfo> sent;
    if (!stamp(queue, device, pBindInfo, bindInfoCount, sent)) {
        guard_.cancel(mark);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    const VkResult result = RealVulkanDispatch::on_vkQueueBindSparse(queue, sent.count_, sent.sent_, fence);
    last_submit_ = result;
    if (result != VK_SUCCESS) {
        guard_.cancel(mark);
        return result;
    }
    guard_.sparse_bound(mark, number(queue), sent.value_);
    timeline_waits_.waited(pBindInfo, bindInfoCount);
    note_fence(fence, sent.semaphore_, sent.value_);
    return result;
}

VkResult VulkanBackend::on_vkSetEvent(VkDevice device, VkEvent event)
{
    AV_SCOPE("VulkanBackend::on_vkSetEvent");
    const VkResult set = RealVulkanDispatch::on_vkSetEvent(device, event);
    if (set == VK_SUCCESS) parked_.service();
    return set;
}

void VulkanBackend::note_waits(VkCommandBuffer commandBuffer, uint32_t count, const VkEvent *events)
{
    AV_SCOPE("VulkanBackend::note_waits");
    for (uint32_t index = 0u; index < count; index++)
        if (host_waits_.record(number(commandBuffer), number(events[index])) != Status::ok) lost_ = true;
}

void VulkanBackend::on_vkCmdWaitEvents(VkCommandBuffer commandBuffer, uint32_t eventCount, const VkEvent *pEvents,
                                       VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask,
                                       uint32_t memoryBarrierCount, const VkMemoryBarrier *pMemoryBarriers,
                                       uint32_t bufferMemoryBarrierCount,
                                       const VkBufferMemoryBarrier *pBufferMemoryBarriers,
                                       uint32_t imageMemoryBarrierCount, const VkImageMemoryBarrier *pImageMemoryBarriers)
{
    AV_SCOPE("VulkanBackend::on_vkCmdWaitEvents");
    if ((srcStageMask & VK_PIPELINE_STAGE_HOST_BIT) != 0u) note_waits(commandBuffer, eventCount, pEvents);
    // The host GPU never waits on an event: a wait the guest leaves unmet would hold the GPU's front end until the
    // kernel resets its ring, and nothing the host can check at submit proves every wait is met (a set may sit in a
    // secondary, behind a reset, on another queue, or never come). A pipeline barrier with the wait's own scopes
    // orders after everything a set earlier in submission order could have covered, so it is a stronger dependency
    // than the wait and never stalls. A set the host makes after submitting is the one case a barrier cannot stand
    // for; those waits name the host stage and their submission parks until the host has set the event.
    VulkanBackend::on_vkCmdPipelineBarrier(commandBuffer, srcStageMask, dstStageMask, 0u, memoryBarrierCount,
                                           pMemoryBarriers, bufferMemoryBarrierCount, pBufferMemoryBarriers,
                                           imageMemoryBarrierCount, pImageMemoryBarriers);
}

bool VulkanBackend::transfers_admitted(VkCommandBuffer commandBuffer, uint32_t buffer_count,
                                       const VkBufferMemoryBarrier *buffers, uint32_t image_count,
                                       const VkImageMemoryBarrier *images)
{
    AV_SCOPE("VulkanBackend::transfers_admitted");
    if (families_.orders(owning_device(number(commandBuffer)), buffer_count, buffers, image_count, images)) return true;
    return refuse_families(transfer_unoffered);
}

bool VulkanBackend::transfers_admitted(VkCommandBuffer commandBuffer, const VkDependencyInfo &dependency)
{
    AV_SCOPE("VulkanBackend::transfers_admitted");
    if (families_.orders(owning_device(number(commandBuffer)), dependency)) return true;
    return refuse_families(transfer_unoffered);
}

void VulkanBackend::on_vkCmdPipelineBarrier(VkCommandBuffer commandBuffer, VkPipelineStageFlags srcStageMask,
                                            VkPipelineStageFlags dstStageMask, VkDependencyFlags dependencyFlags,
                                            uint32_t memoryBarrierCount, const VkMemoryBarrier *pMemoryBarriers,
                                            uint32_t bufferMemoryBarrierCount,
                                            const VkBufferMemoryBarrier *pBufferMemoryBarriers,
                                            uint32_t imageMemoryBarrierCount,
                                            const VkImageMemoryBarrier *pImageMemoryBarriers)
{
    AV_SCOPE("VulkanBackend::on_vkCmdPipelineBarrier");
    if (!transfers_admitted(commandBuffer, bufferMemoryBarrierCount, pBufferMemoryBarriers, imageMemoryBarrierCount,
                            pImageMemoryBarriers))
        return;
    RealVulkanDispatch::on_vkCmdPipelineBarrier(commandBuffer, srcStageMask, dstStageMask, dependencyFlags,
                                                memoryBarrierCount, pMemoryBarriers, bufferMemoryBarrierCount,
                                                pBufferMemoryBarriers, imageMemoryBarrierCount, pImageMemoryBarriers);
}

void VulkanBackend::on_vkCmdPipelineBarrier2(VkCommandBuffer commandBuffer, const VkDependencyInfo *pDependencyInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdPipelineBarrier2");
    if (transfers_admitted(commandBuffer, *pDependencyInfo))
        RealVulkanDispatch::on_vkCmdPipelineBarrier2(commandBuffer, pDependencyInfo);
}

void VulkanBackend::on_vkCmdPipelineBarrier2KHR(VkCommandBuffer commandBuffer, const VkDependencyInfo *pDependencyInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdPipelineBarrier2KHR");
    if (transfers_admitted(commandBuffer, *pDependencyInfo))
        RealVulkanDispatch::on_vkCmdPipelineBarrier2KHR(commandBuffer, pDependencyInfo);
}

void VulkanBackend::on_vkCmdSetEvent2(VkCommandBuffer commandBuffer, VkEvent event, const VkDependencyInfo *pDependencyInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetEvent2");
    if (transfers_admitted(commandBuffer, *pDependencyInfo))
        RealVulkanDispatch::on_vkCmdSetEvent2(commandBuffer, event, pDependencyInfo);
}

void VulkanBackend::on_vkCmdSetEvent2KHR(VkCommandBuffer commandBuffer, VkEvent event,
                                         const VkDependencyInfo *pDependencyInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdSetEvent2KHR");
    if (transfers_admitted(commandBuffer, *pDependencyInfo))
        RealVulkanDispatch::on_vkCmdSetEvent2KHR(commandBuffer, event, pDependencyInfo);
}

// A set on the device never names the host stage (VUID-vkCmdSetEvent2-srcStageMask-09391) and a wait must repeat
// its set's dependency, so only a host set's wait names it. A dependency with no barrier orders nothing after the
// event, whoever sets it, so there is nothing to hold back for the host: parking it would only hold the submission
// that sets the event itself.
bool VulkanBackend::host_settable(const VkDependencyInfo &dependency) const
{
    AV_SCOPE("VulkanBackend::host_settable");
    for (uint32_t index = 0u; index < dependency.memoryBarrierCount; index++)
        if ((dependency.pMemoryBarriers[index].srcStageMask & VK_PIPELINE_STAGE_2_HOST_BIT) != 0u) return true;
    for (uint32_t index = 0u; index < dependency.bufferMemoryBarrierCount; index++)
        if ((dependency.pBufferMemoryBarriers[index].srcStageMask & VK_PIPELINE_STAGE_2_HOST_BIT) != 0u) return true;
    for (uint32_t index = 0u; index < dependency.imageMemoryBarrierCount; index++)
        if ((dependency.pImageMemoryBarriers[index].srcStageMask & VK_PIPELINE_STAGE_2_HOST_BIT) != 0u) return true;
    return false;
}

void VulkanBackend::wait_events2(VkCommandBuffer commandBuffer, uint32_t count, const VkEvent *events,
                                 const VkDependencyInfo *dependencies)
{
    AV_SCOPE("VulkanBackend::wait_events2");
    for (uint32_t index = 0u; index < count; index++)
        if (host_settable(dependencies[index])) note_waits(commandBuffer, 1u, &events[index]);
}

void VulkanBackend::on_vkCmdWaitEvents2(VkCommandBuffer commandBuffer, uint32_t eventCount, const VkEvent *pEvents,
                                        const VkDependencyInfo *pDependencyInfos)
{
    AV_SCOPE("VulkanBackend::on_vkCmdWaitEvents2");
    wait_events2(commandBuffer, eventCount, pEvents, pDependencyInfos);
    // As in on_vkCmdWaitEvents: each event's dependency becomes a barrier of its own, and the GPU never waits.
    for (uint32_t index = 0u; index < eventCount; index++)
        VulkanBackend::on_vkCmdPipelineBarrier2(commandBuffer, &pDependencyInfos[index]);
}

void VulkanBackend::on_vkCmdWaitEvents2KHR(VkCommandBuffer commandBuffer, uint32_t eventCount, const VkEvent *pEvents,
                                           const VkDependencyInfo *pDependencyInfos)
{
    AV_SCOPE("VulkanBackend::on_vkCmdWaitEvents2KHR");
    wait_events2(commandBuffer, eventCount, pEvents, pDependencyInfos);
    for (uint32_t index = 0u; index < eventCount; index++)
        VulkanBackend::on_vkCmdPipelineBarrier2KHR(commandBuffer, &pDependencyInfos[index]);
}

void VulkanBackend::on_vkCmdExecuteCommands(VkCommandBuffer commandBuffer, uint32_t commandBufferCount,
                                            const VkCommandBuffer *pCommandBuffers)
{
    AV_SCOPE("VulkanBackend::on_vkCmdExecuteCommands");
    const uint64_t pool = handles_.parent_of(number(commandBuffer));
    for (uint32_t index = 0u; index < commandBufferCount; index++)
        if (!families_.same_family(pool, handles_.parent_of(number(pCommandBuffers[index])))) {
            refuse_families("a secondary command buffer of another queue family than its primary's was executed");
            return;
        }
    if (host_waits_.any())
        for (uint32_t index = 0u; index < commandBufferCount; index++)
            if (host_waits_.inherit(number(commandBuffer), number(pCommandBuffers[index])) != Status::ok) lost_ = true;
    RealVulkanDispatch::on_vkCmdExecuteCommands(commandBuffer, commandBufferCount, pCommandBuffers);
}

void VulkanBackend::forget_recording(uint64_t buffer)
{
    AV_SCOPE("VulkanBackend::forget_recording");
    host_waits_.forget_buffer(buffer);
    bound_buffers_.forget(buffer);
}

void VulkanBackend::forget_recordings_under(uint64_t pool)
{
    AV_SCOPE("VulkanBackend::forget_recordings_under");
    if (!host_waits_.any() && bound_buffers_.count() == 0u) return;
    handles_.for_each_child(pool, [this](uint64_t child) { forget_recording(child); });
}

void VulkanBackend::forget_recordings_of(uint64_t device)
{
    AV_SCOPE("VulkanBackend::forget_recordings_of");
    if (!host_waits_.any() && bound_buffers_.count() == 0u) return;
    handles_.for_each_child(device, [this](uint64_t child) {
        host_waits_.forget_event(child);
        forget_recordings_under(child);
    });
}

void VulkanBackend::pace_window(uint64_t mark, uint64_t device)
{
    AV_SCOPE("VulkanBackend::pace_window");
    if (!work_window_.full()) return;
    const uint64_t before = work_window_.roll(mark);
    if (before != 0u) static_cast<void>(guard_.quiesce_marks(&before, 1u, device));
}

void VulkanBackend::on_vkCmdCopyBuffer(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkBuffer dstBuffer,
                                       uint32_t regionCount, const VkBufferCopy *pRegions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyBuffer");
    for (uint32_t region = 0u; region < regionCount && pRegions != nullptr; region++) work_window_.add(pRegions[region].size);
    RealVulkanDispatch::on_vkCmdCopyBuffer(commandBuffer, srcBuffer, dstBuffer, regionCount, pRegions);
}

void VulkanBackend::on_vkCmdFillBuffer(VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset,
                                       VkDeviceSize size, uint32_t data)
{
    AV_SCOPE("VulkanBackend::on_vkCmdFillBuffer");
    work_window_.add(size == VK_WHOLE_SIZE ? GpuWorkWindow::window_bytes : size);
    RealVulkanDispatch::on_vkCmdFillBuffer(commandBuffer, dstBuffer, dstOffset, size, data);
}

void VulkanBackend::on_vkCmdCopyImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout,
                                      VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount,
                                      const VkImageCopy *pRegions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyImage");
    for (uint32_t region = 0u; region < regionCount && pRegions != nullptr; region++)
        work_window_.add(uint64_t{pRegions[region].extent.width} * pRegions[region].extent.height *
                         pRegions[region].extent.depth * 4u);
    RealVulkanDispatch::on_vkCmdCopyImage(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout,
                                          regionCount, pRegions);
}

void VulkanBackend::on_vkCmdCopyBufferToImage(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkImage dstImage,
                                              VkImageLayout dstImageLayout, uint32_t regionCount,
                                              const VkBufferImageCopy *pRegions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyBufferToImage");
    for (uint32_t region = 0u; region < regionCount && pRegions != nullptr; region++)
        work_window_.add(uint64_t{pRegions[region].imageExtent.width} * pRegions[region].imageExtent.height *
                         pRegions[region].imageExtent.depth * 4u);
    RealVulkanDispatch::on_vkCmdCopyBufferToImage(commandBuffer, srcBuffer, dstImage, dstImageLayout, regionCount,
                                                  pRegions);
}

void VulkanBackend::on_vkCmdCopyImageToBuffer(VkCommandBuffer commandBuffer, VkImage srcImage,
                                              VkImageLayout srcImageLayout, VkBuffer dstBuffer, uint32_t regionCount,
                                              const VkBufferImageCopy *pRegions)
{
    AV_SCOPE("VulkanBackend::on_vkCmdCopyImageToBuffer");
    for (uint32_t region = 0u; region < regionCount && pRegions != nullptr; region++)
        work_window_.add(uint64_t{pRegions[region].imageExtent.width} * pRegions[region].imageExtent.height *
                         pRegions[region].imageExtent.depth * 4u);
    RealVulkanDispatch::on_vkCmdCopyImageToBuffer(commandBuffer, srcImage, srcImageLayout, dstBuffer, regionCount,
                                                  pRegions);
}

}
