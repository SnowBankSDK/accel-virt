#include "core/platform/poll_clock.hpp"
#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/generous_budget.hpp"
#include "harness/executor/vulkan_backend_probe.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/vulkan/vk_protocol_ids.h"
#include "proto/generated/vulkan/vk_serialize.h"

#include <vulkan/vulkan.h>

#include <cstdint>

namespace {

class FakeClock final : public av::PollClock {
public:
    std::uint64_t now_nanoseconds() const override { return now; }
    void          pause(std::uint64_t) override {}

    std::uint64_t now = 1000u;
};

struct Submit2Driver {
    std::uint32_t   submits = 0u;
    VkFence         fence = VK_NULL_HANDLE;
    VkCommandBuffer buffer = VK_NULL_HANDLE;
    VkResult        result = VK_SUCCESS;
};

Submit2Driver submit2_driver;

struct EventDriver {
    std::uint32_t      sets = 0u;
    std::uint32_t      resets_recorded = 0u;
    std::uint32_t      host_resets = 0u;
    VkEventCreateFlags created_flags = ~VkEventCreateFlags{0};
};

EventDriver event_driver;

struct Rig : av::VulkanWireRig {
    Rig() : probe(backend())
    {
        av::fake_vulkan = av::FakeVulkanDriver{};
        av::fake_vulkan.families = 1u;
        av::fake_vulkan.family_flags[0] = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
        submit2_driver = Submit2Driver{};
        event_driver = EventDriver{};
        probe.use_clock(clock);
        recorder = command_buffer(pool(0u));
    }

    bool submit2(std::uint64_t on_queue, std::uint64_t command_buffer_handle, std::uint64_t guest_fence)
    {
        av::WireWriter writer = frame();
        writer.write_pod(on_queue);
        writer.write_pod<std::uint32_t>(1u);
        VkCommandBufferSubmitInfo buffer = {};
        buffer.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        buffer.commandBuffer = reinterpret_cast<VkCommandBuffer>(command_buffer_handle);
        VkSubmitInfo2 info = {};
        info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        info.commandBufferInfoCount = 1u;
        info.pCommandBufferInfos = &buffer;
        av::vkproto::serialize_VkSubmitInfo2(writer, identity(), info);
        writer.write_pod(guest_fence);
        return send(av::vkproto::kCmd_vkQueueSubmit2, writer) && result() == VK_SUCCESS;
    }

    VkSubmitInfo2 direct_submit(std::uint64_t command_buffer_handle)
    {
        direct_buffer = {};
        direct_buffer.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        direct_buffer.commandBuffer = reinterpret_cast<VkCommandBuffer>(command_buffer_handle);
        VkSubmitInfo2 info = {};
        info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        info.commandBufferInfoCount = 1u;
        info.pCommandBufferInfos = &direct_buffer;
        return info;
    }

    VkCommandBufferSubmitInfo direct_buffer = {};

    bool submit_both(std::uint64_t first, std::uint64_t second)
    {
        av::WireWriter writer = frame();
        writer.write_pod(queue);
        writer.write_pod<std::uint32_t>(1u);
        const VkCommandBuffer buffers[2] = {reinterpret_cast<VkCommandBuffer>(first),
                                            reinterpret_cast<VkCommandBuffer>(second)};
        VkSubmitInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        info.commandBufferCount = 2u;
        info.pCommandBuffers = buffers;
        av::vkproto::serialize_VkSubmitInfo(writer, identity(), info);
        writer.write_pod(fence());
        return send(av::vkproto::kCmd_vkQueueSubmit, writer) && result() == VK_SUCCESS;
    }

    void sets(std::uint64_t buffer, std::uint64_t on_event)
    {
        backend().on_vkCmdSetEvent(reinterpret_cast<VkCommandBuffer>(buffer), reinterpret_cast<VkEvent>(on_event),
                                   VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    }

    VkResult host_reset(std::uint64_t on_event)
    {
        return backend().on_vkResetEvent(reinterpret_cast<VkDevice>(av::VulkanWireRig::device),
                                         reinterpret_cast<VkEvent>(on_event));
    }

    std::uint64_t waiting(std::uint64_t on_event, VkPipelineStageFlags source = VK_PIPELINE_STAGE_HOST_BIT)
    {
        const std::uint64_t buffer = command_buffer(pool_);
        CHECK(wait_events(buffer, &on_event, 1u, source));
        return buffer;
    }

    void reset(std::uint64_t event_handle)
    {
        av::fake_vulkan.event_status[av::fake_event_index(reinterpret_cast<VkEvent>(event_handle))] = VK_EVENT_RESET;
    }

    FakeClock                 clock;
    av::VulkanBackendProbe    probe;
    std::uint64_t             recorder = 0u;
    std::uint64_t             pool_ = 0u;
};

struct Armed : Rig {
    Armed()
    {
        pool_ = pool(0u);
        event_handle = event();
        reset(event_handle);
    }

    std::uint64_t event_handle = 0u;
};

}

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue, uint32_t count, const VkSubmitInfo2 *submits, VkFence fence)
{ submit2_driver.submits++;
  submit2_driver.fence = fence;
  submit2_driver.buffer = count != 0u && submits[0].commandBufferInfoCount != 0u
                              ? submits[0].pCommandBufferInfos[0].commandBuffer
                              : VK_NULL_HANDLE;
  return submit2_driver.result; }

VKAPI_ATTR void VKAPI_CALL vkCmdSetEvent(VkCommandBuffer, VkEvent, VkPipelineStageFlags)
{ event_driver.sets++; }

VKAPI_ATTR void VKAPI_CALL vkCmdExecuteCommands(VkCommandBuffer, uint32_t, const VkCommandBuffer *) {}

VKAPI_ATTR void VKAPI_CALL vkCmdSetEvent2(VkCommandBuffer, VkEvent, const VkDependencyInfo *)
{ event_driver.sets++; }

VKAPI_ATTR void VKAPI_CALL vkCmdResetEvent2(VkCommandBuffer, VkEvent, VkPipelineStageFlags2)
{ event_driver.resets_recorded++; }

VKAPI_ATTR void VKAPI_CALL vkCmdResetEvent(VkCommandBuffer, VkEvent, VkPipelineStageFlags)
{ event_driver.resets_recorded++; }

VKAPI_ATTR VkResult VKAPI_CALL vkResetEvent(VkDevice, VkEvent event)
{ event_driver.host_resets++;
  av::fake_vulkan.event_status[av::fake_event_index(event)] = VK_EVENT_RESET;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateEvent(VkDevice, const VkEventCreateInfo *create, const VkAllocationCallbacks *,
                                             VkEvent *event)
{ event_driver.created_flags = create->flags;
  *event = reinterpret_cast<VkEvent>(std::uintptr_t{0x4400u});
  return VK_SUCCESS; }

}

TEST(vulkan_event_parking, a_submit_that_waits_on_a_reset_host_event_parks_and_still_answers_success)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  const std::uint64_t fence = rig.fence();
  CHECK(rig.submit(rig.queue, buffer, fence));
  CHECK_EQ(av::fake_vulkan.submits, 0u);
  CHECK_EQ(rig.probe.parked().count(), 1u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_event_parking, vkSetEvent_releases_the_parked_batch_with_its_own_fence_and_only_then)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  const std::uint64_t fence = rig.fence();
  CHECK(rig.submit(rig.queue, buffer, fence));
  CHECK(av::fake_vulkan.submitted_fence[0] == nullptr);
  CHECK(rig.set_event(rig.event_handle));
  CHECK_EQ(av::fake_vulkan.events_set, 1u);
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK(av::fake_vulkan.submitted_fence[0] == reinterpret_cast<VkFence>(fence));
  CHECK(av::fake_vulkan.submitted_buffer[0] == reinterpret_cast<VkCommandBuffer>(buffer));
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_event_parking, a_host_event_that_is_already_set_submits_at_once)
{ Armed rig;
  av::fake_vulkan.event_status[av::fake_event_index(reinterpret_cast<VkEvent>(rig.event_handle))] = VK_EVENT_SET;
  CHECK(rig.submit(rig.queue, rig.waiting(rig.event_handle), rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(rig.probe.parked().count(), 0u); }

TEST(vulkan_event_parking, a_wait_whose_source_stage_is_not_the_host_parks_too_and_loses_the_device_if_nothing_sets_its_event)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 0u);
  CHECK_EQ(rig.probe.parked().count(), 1u);
  rig.clock.now += av::VulkanParkedSubmits::park_nanoseconds;
  static_cast<void>(rig.backend().poll());
  CHECK(rig.backend().lost());
  CHECK_EQ(av::fake_vulkan.submits, 0u); }

TEST(vulkan_event_parking, a_wait_on_an_event_the_gpu_set_by_an_earlier_submission_goes_once_the_status_shows_it)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle, VK_PIPELINE_STAGE_TRANSFER_BIT);
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(rig.probe.parked().count(), 1u);
  av::fake_vulkan.event_status[av::fake_event_index(reinterpret_cast<VkEvent>(rig.event_handle))] = VK_EVENT_SET;
  CHECK(!rig.backend().poll());
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_event_parking, a_wait_after_its_own_buffer_set_the_event_is_met_on_the_gpu_and_never_parks)
{ Armed rig;
  const std::uint64_t buffer = rig.command_buffer(rig.pool_);
  rig.sets(buffer, rig.event_handle);
  CHECK_EQ(event_driver.sets, 1u);
  CHECK(rig.wait_events(buffer, &rig.event_handle, 1u, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT));
  CHECK(!rig.probe.host_waits().waits(buffer, rig.event_handle));
  CHECK(rig.probe.host_waits().sets(buffer, rig.event_handle));
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(av::fake_vulkan.event_polls, 0u);
  CHECK(rig.probe.host_waits().invariants_hold()); }

TEST(vulkan_event_parking, a_reset_recorded_after_the_set_makes_a_later_wait_of_the_same_buffer_count_again)
{ Armed rig;
  const std::uint64_t buffer = rig.command_buffer(rig.pool_);
  rig.sets(buffer, rig.event_handle);
  rig.backend().on_vkCmdResetEvent(reinterpret_cast<VkCommandBuffer>(buffer), reinterpret_cast<VkEvent>(rig.event_handle),
                                   VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  CHECK_EQ(event_driver.resets_recorded, 1u);
  CHECK(!rig.probe.host_waits().sets(buffer, rig.event_handle));
  CHECK(rig.wait_events(buffer, &rig.event_handle, 1u, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT));
  CHECK(rig.probe.host_waits().waits(buffer, rig.event_handle));
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(rig.probe.parked().count(), 1u); }

TEST(vulkan_event_parking, a_wait_on_an_event_an_earlier_buffer_of_the_same_submit_sets_goes_at_once_and_one_a_later_buffer_sets_parks)
{ Armed rig;
  const std::uint64_t setter = rig.command_buffer(rig.pool_);
  rig.sets(setter, rig.event_handle);
  const std::uint64_t waiter = rig.waiting(rig.event_handle, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  CHECK(rig.submit_both(setter, waiter));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK(rig.submit_both(waiter, setter));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(rig.probe.parked().count(), 1u); }

TEST(vulkan_event_parking, an_executed_secondary_brings_its_sets_and_waits_into_the_primary)
{ Armed rig;
  const std::uint64_t secondary = rig.command_buffer(rig.pool_);
  rig.sets(secondary, rig.event_handle);
  const std::uint64_t primary = rig.command_buffer(rig.pool_);
  const VkCommandBuffer executed[1] = {reinterpret_cast<VkCommandBuffer>(secondary)};
  const std::uint64_t other_event = rig.event();
  CHECK(rig.wait_events(secondary, &other_event, 1u, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT));
  rig.backend().on_vkCmdExecuteCommands(reinterpret_cast<VkCommandBuffer>(primary), 1u, executed);
  CHECK(rig.probe.host_waits().sets(primary, rig.event_handle));
  CHECK(rig.probe.host_waits().waits(primary, other_event));
  CHECK(rig.wait_events(primary, &rig.event_handle, 1u, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT));
  CHECK(!rig.probe.host_waits().waits(primary, rig.event_handle)); }

TEST(vulkan_event_parking, the_host_cannot_reset_a_set_event_a_submission_the_gpu_has_not_finished_waits_on)
{ Armed rig;
  av::fake_vulkan.event_status[av::fake_event_index(reinterpret_cast<VkEvent>(rig.event_handle))] = VK_EVENT_SET;
  const std::uint64_t buffer = rig.waiting(rig.event_handle, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  av::fake_vulkan.fence_status = VK_NOT_READY;
  av::fake_vulkan.wait_result = VK_TIMEOUT;
  CHECK_EQ(static_cast<int>(rig.host_reset(rig.event_handle)), static_cast<int>(VK_ERROR_DEVICE_LOST));
  CHECK_EQ(event_driver.host_resets, 0u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("reset while a submission the GPU had not finished still waited on it")); }

TEST(vulkan_event_parking, the_host_resets_an_event_once_the_gpu_passed_every_wait_on_it_or_when_it_is_already_reset)
{ Armed rig;
  CHECK_EQ(static_cast<int>(rig.host_reset(rig.event_handle)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(event_driver.host_resets, 1u);
  av::fake_vulkan.event_status[av::fake_event_index(reinterpret_cast<VkEvent>(rig.event_handle))] = VK_EVENT_SET;
  const std::uint64_t buffer = rig.waiting(rig.event_handle, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(static_cast<int>(rig.host_reset(rig.event_handle)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(event_driver.host_resets, 2u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_event_parking, a_device_only_event_is_made_on_the_host_without_the_flag_so_its_status_can_be_asked)
{ Armed rig;
  VkEventCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_EVENT_CREATE_INFO;
  create.flags = VK_EVENT_CREATE_DEVICE_ONLY_BIT;
  VkEvent made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateEvent(reinterpret_cast<VkDevice>(av::VulkanWireRig::device), &create,
                                                            nullptr, &made)),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(event_driver.created_flags, VkEventCreateFlags{0}); }

TEST(vulkan_event_parking, an_ordinary_submit_asks_no_event_and_parks_nothing)
{ Armed rig;
  CHECK(rig.submit(rig.queue, rig.recorder, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(av::fake_vulkan.event_polls, 0u);
  CHECK(!rig.probe.host_waits().any()); }

TEST(vulkan_event_parking, a_submit_without_host_waits_asks_no_event_even_while_another_buffer_waits_on_one)
{ Armed rig;
  static_cast<void>(rig.waiting(rig.event_handle));
  CHECK(rig.submit(rig.queue, rig.recorder, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(av::fake_vulkan.event_polls, 0u); }

TEST(vulkan_event_parking, later_batches_on_the_same_queue_park_behind_and_release_in_order)
{ Armed rig;
  const std::uint64_t first = rig.waiting(rig.event_handle);
  const std::uint64_t second = rig.command_buffer(rig.pool_);
  CHECK(rig.submit(rig.queue, first, rig.fence()));
  CHECK(rig.submit(rig.queue, second, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 0u);
  CHECK_EQ(rig.probe.parked().count(), 2u);
  CHECK(rig.set_event(rig.event_handle));
  CHECK_EQ(av::fake_vulkan.submits, 2u);
  CHECK(av::fake_vulkan.submitted_buffer[0] == reinterpret_cast<VkCommandBuffer>(first));
  CHECK(av::fake_vulkan.submitted_buffer[1] == reinterpret_cast<VkCommandBuffer>(second)); }

TEST(vulkan_event_parking, a_batch_on_another_queue_is_not_held_by_a_parked_one)
{ Armed rig;
  CHECK(rig.submit(rig.queue, rig.waiting(rig.event_handle), rig.fence()));
  CHECK(rig.submit(rig.other_queue, rig.recorder, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK(av::fake_vulkan.submitted_queue[0] == reinterpret_cast<VkQueue>(rig.other_queue)); }

TEST(vulkan_event_parking, a_batch_waiting_on_a_semaphore_a_parked_batch_signals_parks_too_and_follows_it)
{ Armed rig;
  const std::uint64_t semaphore = rig.semaphore();
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  CHECK(rig.submit(rig.queue, buffer, rig.fence(), nullptr, 0u, &semaphore, 1u));
  CHECK(rig.submit(rig.other_queue, rig.recorder, rig.fence(), &semaphore, 1u));
  CHECK_EQ(av::fake_vulkan.submits, 0u);
  CHECK_EQ(rig.probe.parked().count(), 2u);
  CHECK(rig.set_event(rig.event_handle));
  CHECK_EQ(av::fake_vulkan.submits, 2u);
  CHECK(av::fake_vulkan.submitted_queue[0] == reinterpret_cast<VkQueue>(rig.queue));
  CHECK(av::fake_vulkan.submitted_queue[1] == reinterpret_cast<VkQueue>(rig.other_queue)); }

TEST(vulkan_event_parking, a_batch_parked_for_a_second_is_dropped_unsubmitted_and_the_device_is_lost)
{ Armed rig;
  CHECK(rig.submit(rig.queue, rig.waiting(rig.event_handle), rig.fence()));
  rig.clock.now += av::VulkanParkedSubmits::park_nanoseconds - 1u;
  CHECK(rig.backend().poll());
  CHECK(!rig.backend().lost());
  rig.clock.now += 1u;
  static_cast<void>(rig.backend().poll());
  CHECK(rig.backend().lost());
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK_EQ(av::fake_vulkan.submits, 0u); }

TEST(vulkan_event_parking, the_timeout_is_found_by_the_next_command_without_any_poll)
{ Armed rig;
  CHECK(rig.submit(rig.queue, rig.waiting(rig.event_handle), rig.fence()));
  rig.clock.now += av::VulkanParkedSubmits::park_nanoseconds;
  CHECK(rig.submit(rig.other_queue, rig.recorder, rig.fence()));
  CHECK(rig.backend().lost());
  CHECK_EQ(av::fake_vulkan.submits, 0u); }

TEST(vulkan_event_parking, destroying_the_event_of_a_parked_batch_loses_the_device_without_submitting_it)
{ Armed rig;
  CHECK(rig.submit(rig.queue, rig.waiting(rig.event_handle), rig.fence()));
  CHECK(rig.destroy_event(rig.event_handle));
  CHECK_EQ(av::fake_vulkan.events_destroyed, 1u);
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK_EQ(av::fake_vulkan.submits, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_event_parking, closing_the_context_drops_parked_batches_without_submitting_and_drains)
{ Armed rig;
  CHECK(rig.submit(rig.queue, rig.waiting(rig.event_handle), rig.fence()));
  av::GenerousBudget budget;
  CHECK(rig.backend().drain(budget.budget()));
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK_EQ(av::fake_vulkan.submits, 0u); }

TEST(vulkan_event_parking, every_second_style_wait_is_noted_whatever_barriers_its_dependency_holds)
{ Armed rig;
  const std::uint64_t quiet = rig.command_buffer(rig.pool_);
  const std::uint64_t barred = rig.command_buffer(rig.pool_);
  const std::uint64_t bare = rig.command_buffer(rig.pool_);
  CHECK(rig.wait_events2(quiet, rig.event_handle, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, true));
  CHECK(rig.wait_events2(barred, rig.event_handle, VK_PIPELINE_STAGE_2_HOST_BIT, true));
  CHECK(rig.wait_events2(bare, rig.event_handle, 0u, false));
  CHECK(rig.probe.host_waits().waits(quiet, rig.event_handle));
  CHECK(rig.probe.host_waits().waits(barred, rig.event_handle));
  CHECK(rig.probe.host_waits().waits(bare, rig.event_handle));
  CHECK(rig.submit(rig.queue, quiet, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 0u);
  CHECK_EQ(rig.probe.parked().count(), 1u); }

TEST(vulkan_event_parking, a_parked_batch_keeps_its_buffers_pinned_until_it_is_released_or_dropped)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK(rig.probe.guard().mark_of(buffer, rig.device) != 0u);
  CHECK(rig.probe.guard().reached(rig.device) < rig.probe.guard().mark_of(buffer, rig.device));
  CHECK(rig.set_event(rig.event_handle));
  CHECK(rig.probe.guard().invariants_hold()); }

TEST(vulkan_event_parking, beginning_a_buffer_again_forgets_the_events_it_waited_on)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  CHECK(rig.probe.host_waits().waits(buffer, rig.event_handle));
  CHECK(rig.begin(buffer));
  CHECK(!rig.probe.host_waits().waits(buffer, rig.event_handle));
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u); }

TEST(vulkan_event_parking, setting_the_event_through_the_backend_releases_the_parked_batch_and_answers_the_driver_s_code)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(rig.probe.parked().count(), 1u);
  const VkResult set = rig.backend().on_vkSetEvent(reinterpret_cast<VkDevice>(av::VulkanWireRig::device),
                                                   reinterpret_cast<VkEvent>(rig.event_handle));
  CHECK_EQ(static_cast<int>(set), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(av::fake_vulkan.events_set, 1u);
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK(av::fake_vulkan.submitted_buffer[0] == reinterpret_cast<VkCommandBuffer>(buffer));
  CHECK_EQ(rig.probe.parked().count(), 0u); }

TEST(vulkan_event_parking, a_second_style_submit_that_waits_on_a_reset_host_event_parks_and_goes_with_its_fence_once_set)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  const std::uint64_t fence = rig.fence();
  CHECK(rig.submit2(rig.queue, buffer, fence));
  CHECK_EQ(submit2_driver.submits, 0u);
  CHECK_EQ(rig.probe.parked().count(), 1u);
  CHECK(rig.set_event(rig.event_handle));
  CHECK_EQ(submit2_driver.submits, 1u);
  CHECK(submit2_driver.fence == reinterpret_cast<VkFence>(fence));
  CHECK(submit2_driver.buffer == reinterpret_cast<VkCommandBuffer>(buffer));
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_event_parking, a_second_style_submit_with_no_host_wait_reaches_the_driver_at_once_and_its_failure_is_answered)
{ Armed rig;
  const VkQueue       queue = reinterpret_cast<VkQueue>(av::VulkanWireRig::queue);
  const VkFence       fence = reinterpret_cast<VkFence>(rig.fence());
  const VkSubmitInfo2 info = rig.direct_submit(rig.recorder);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkQueueSubmit2(queue, 1u, &info, fence)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(submit2_driver.submits, 1u);
  CHECK(submit2_driver.fence == fence);
  CHECK(submit2_driver.buffer == reinterpret_cast<VkCommandBuffer>(rig.recorder));
  CHECK_EQ(static_cast<int>(rig.backend().on_vkQueueSubmit2KHR(queue, 1u, &info, fence)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(submit2_driver.submits, 2u);
  submit2_driver.result = VK_ERROR_DEVICE_LOST;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkQueueSubmit2(queue, 1u, &info, fence)),
           static_cast<int>(VK_ERROR_DEVICE_LOST));
  CHECK_EQ(static_cast<int>(rig.backend().on_vkQueueSubmit2KHR(queue, 1u, &info, fence)),
           static_cast<int>(VK_ERROR_DEVICE_LOST));
  CHECK_EQ(submit2_driver.submits, 4u);
  CHECK_EQ(rig.probe.parked().count(), 0u); }

TEST(vulkan_event_parking, destroying_the_device_forgets_every_host_wait_its_buffers_and_events_held)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  CHECK(rig.probe.host_waits().waits(buffer, rig.event_handle));
  CHECK(rig.destroy_device());
  CHECK(!rig.probe.host_waits().any());
  CHECK(rig.probe.host_waits().invariants_hold()); }

TEST(vulkan_event_parking, a_later_device_s_buffer_that_reuses_a_destroyed_buffer_s_handle_waits_on_no_stale_event)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  CHECK(rig.destroy_device());
  rig.known(av::VulkanWireRig::physical, av::vkproto::HandleKind::device, av::VulkanWireRig::device);
  rig.known(av::VulkanWireRig::device, av::vkproto::HandleKind::queue, av::VulkanWireRig::queue);
  rig.known(rig.pool(0u), av::vkproto::HandleKind::command_buffer, buffer);
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(av::fake_vulkan.event_polls, 0u);
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK_EQ(av::fake_vulkan.submits, 1u); }

TEST(vulkan_event_parking, a_parked_batch_whose_replay_stops_before_the_driver_loses_the_device_instead_of_vanishing)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(rig.probe.parked().count(), 1u);
  av::fake_vulkan.fence_status = VK_NOT_READY;
  av::fake_vulkan.wait_result = VK_TIMEOUT;
  std::uint32_t sent = 0u;
  while (rig.submit(rig.other_queue, rig.recorder, rig.fence())) sent++;
  CHECK_EQ(rig.result(), VK_ERROR_OUT_OF_HOST_MEMORY);
  CHECK_EQ(av::fake_vulkan.submits, sent);
  CHECK(!rig.backend().lost());
  CHECK(rig.set_event(rig.event_handle));
  CHECK_EQ(av::fake_vulkan.submits, sent);
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("failed when it was sent at last")); }

TEST(vulkan_event_parking, second_style_sets_and_resets_are_noted_like_the_first_style_ones)
{ Armed rig;
  const std::uint64_t buffer = rig.command_buffer(rig.pool_);
  const auto recorded = reinterpret_cast<VkCommandBuffer>(buffer);
  const auto event = reinterpret_cast<VkEvent>(rig.event_handle);
  VkDependencyInfo dependency = {};
  dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  rig.backend().on_vkCmdSetEvent2(recorded, event, &dependency);
  CHECK(rig.probe.host_waits().sets(buffer, rig.event_handle));
  rig.backend().on_vkCmdResetEvent2(recorded, event, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  CHECK(!rig.probe.host_waits().sets(buffer, rig.event_handle));
  rig.backend().on_vkCmdSetEvent2KHR(recorded, event, &dependency);
  CHECK(rig.probe.host_waits().sets(buffer, rig.event_handle));
  rig.backend().on_vkCmdResetEvent2KHR(recorded, event, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  CHECK(!rig.probe.host_waits().sets(buffer, rig.event_handle));
  CHECK_EQ(event_driver.sets, 2u);
  CHECK_EQ(event_driver.resets_recorded, 2u); }
