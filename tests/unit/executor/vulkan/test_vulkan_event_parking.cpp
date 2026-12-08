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

std::uint32_t event_sets = 0u;

struct Rig : av::VulkanWireRig {
    Rig() : probe(backend())
    {
        av::fake_vulkan = av::FakeVulkanDriver{};
        av::fake_vulkan.families = 1u;
        av::fake_vulkan.family_flags[0] = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
        submit2_driver = Submit2Driver{};
        event_sets = 0u;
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

VKAPI_ATTR void VKAPI_CALL vkCmdSetEvent2(VkCommandBuffer, VkEvent, const VkDependencyInfo *)
{ event_sets++; }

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

TEST(vulkan_event_parking, a_wait_whose_source_stage_is_not_the_host_never_asks_the_event_and_never_parks)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(av::fake_vulkan.event_polls, 0u); }

TEST(vulkan_event_parking, a_wait_on_an_event_nothing_ever_sets_reaches_the_gpu_as_a_barrier_and_submits_at_once)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
  CHECK_EQ(av::fake_vulkan.waits_recorded, 0u);
  CHECK_EQ(av::fake_vulkan.barriers_recorded, 1u);
  CHECK_EQ(av::fake_vulkan.barrier_source, VkPipelineStageFlags{VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT});
  CHECK_EQ(av::fake_vulkan.barrier_destination, VkPipelineStageFlags{VK_PIPELINE_STAGE_ALL_COMMANDS_BIT});
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(rig.probe.parked().count(), 0u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_event_parking, a_host_sourced_wait_also_reaches_the_gpu_only_as_a_barrier_while_its_submit_parks)
{ Armed rig;
  const std::uint64_t buffer = rig.waiting(rig.event_handle);
  CHECK_EQ(av::fake_vulkan.waits_recorded, 0u);
  CHECK_EQ(av::fake_vulkan.barriers_recorded, 1u);
  CHECK_EQ(av::fake_vulkan.barrier_source, VkPipelineStageFlags{VK_PIPELINE_STAGE_HOST_BIT});
  CHECK(rig.submit(rig.queue, buffer, rig.fence()));
  CHECK_EQ(rig.probe.parked().count(), 1u);
  CHECK(rig.set_event(rig.event_handle));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK_EQ(av::fake_vulkan.waits_recorded, 0u); }

TEST(vulkan_event_parking, each_dependency_of_a_second_style_wait_becomes_a_barrier_of_its_own_and_no_event_wait)
{ Armed rig;
  const std::uint64_t barred = rig.command_buffer(rig.pool_);
  const std::uint64_t bare = rig.command_buffer(rig.pool_);
  CHECK(rig.wait_events2(barred, rig.event_handle, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, true));
  CHECK_EQ(av::fake_vulkan.barriers2_recorded, 1u);
  CHECK_EQ(av::fake_vulkan.barrier2_source, VkPipelineStageFlags2{VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT});
  CHECK(rig.wait_events2(bare, rig.event_handle, 0u, false));
  CHECK_EQ(av::fake_vulkan.barriers2_recorded, 2u);
  CHECK_EQ(av::fake_vulkan.waits_recorded, 0u);
  CHECK(rig.submit(rig.queue, barred, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK(!rig.backend().lost()); }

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

TEST(vulkan_event_parking, only_a_dependency_with_a_host_barrier_is_host_settable_and_one_with_no_barrier_is_not)
{ Armed rig;
  const std::uint64_t quiet = rig.command_buffer(rig.pool_);
  const std::uint64_t barred = rig.command_buffer(rig.pool_);
  const std::uint64_t bare = rig.command_buffer(rig.pool_);
  CHECK(rig.wait_events2(quiet, rig.event_handle, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, true));
  CHECK(rig.wait_events2(barred, rig.event_handle, VK_PIPELINE_STAGE_2_HOST_BIT, true));
  CHECK(rig.wait_events2(bare, rig.event_handle, 0u, false));
  CHECK(!rig.probe.host_waits().waits(quiet, rig.event_handle));
  CHECK(rig.probe.host_waits().waits(barred, rig.event_handle));
  CHECK(!rig.probe.host_waits().waits(bare, rig.event_handle));
  CHECK(rig.submit(rig.queue, quiet, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK(rig.submit(rig.queue, bare, rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 2u);
  CHECK(rig.submit(rig.other_queue, barred, rig.fence()));
  CHECK_EQ(rig.probe.parked().count(), 1u); }

TEST(vulkan_event_parking, a_buffer_that_sets_an_event_and_waits_on_it_with_an_empty_dependency_submits_at_once_and_keeps_its_device)
{ Armed rig;
  const std::uint64_t buffer = rig.command_buffer(rig.pool_);
  av::WireWriter writer = rig.frame();
  writer.write_pod(buffer);
  writer.write_pod(rig.event_handle);
  VkDependencyInfo empty = {};
  empty.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  av::vkproto::serialize_VkDependencyInfo(writer, rig.identity(), empty);
  CHECK(rig.send(av::vkproto::kCmd_vkCmdSetEvent2, writer));
  CHECK_EQ(event_sets, 1u);
  CHECK(rig.wait_events2(buffer, rig.event_handle, 0u, false));
  CHECK(!rig.probe.host_waits().any());
  CHECK(rig.submit2(rig.queue, buffer, rig.fence()));
  CHECK_EQ(submit2_driver.submits, 1u);
  CHECK_EQ(av::fake_vulkan.event_polls, 0u);
  CHECK_EQ(rig.probe.parked().count(), 0u);
  rig.clock.now += av::VulkanParkedSubmits::park_nanoseconds;
  static_cast<void>(rig.backend().poll());
  CHECK(!rig.backend().lost()); }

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
  CHECK(rig.probe.open_device(av::VulkanWireRig::physical, av::VulkanWireRig::device, &av::VulkanWireRig::every_kind,
                              1u) == av::Status::ok);
  CHECK(rig.probe.queue_on(av::VulkanWireRig::queue, av::VulkanWireRig::device, 0u) == av::Status::ok);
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
