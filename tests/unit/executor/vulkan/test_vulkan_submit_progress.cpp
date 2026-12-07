#include "executor/monotonic_clock.hpp"
#include "harness/executor/generous_budget.hpp"
#include "executor/teardown_budget.hpp"
#include "executor/vulkan/vulkan_queue_timelines.hpp"
#include "executor/vulkan/vulkan_submit_progress.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>

namespace {

constexpr std::uint32_t most_fences = 300u;

struct FakeFence {
    VkDevice device = nullptr;
    bool     alive = false;
    bool     signalled = false;
    bool     lost = false;
};

struct FakeDriver {
    FakeFence     fences[most_fences] = {};
    std::uint32_t made = 0u;
    std::uint32_t destroyed = 0u;
    std::uint32_t resets = 0u;
    std::uint32_t polls = 0u;
    std::uint32_t waits = 0u;
    std::uint32_t submits = 0u;
    bool          create_fails = false;
    bool          submit_fails = false;
    bool          idle_fails = false;
    bool          submit_lost = false;
    std::uint32_t idles = 0u;
    std::uint64_t last_wait_ns = 0u;
    VkFence       last_submitted = VK_NULL_HANDLE;
};

FakeDriver driver;

struct FakeTimeline {
    bool          alive = false;
    std::uint64_t counter = 0u;
};

constexpr std::uint32_t most_timelines = 16u;

struct TimelineDriver {
    FakeTimeline  timelines[most_timelines] = {};
    std::uint32_t made = 0u;
    std::uint32_t destroyed = 0u;
    std::uint32_t reads = 0u;
    std::uint32_t waits = 0u;
    std::uint64_t last_wait_ns = 0u;
    bool          create_fails = false;
    bool          lose = false;
};

TimelineDriver timeline_driver;

FakeTimeline &timeline_of(VkSemaphore semaphore)
{
    return timeline_driver.timelines[reinterpret_cast<std::uintptr_t>(semaphore) - 1u];
}

std::uint32_t index_of(VkFence fence)
{
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(fence)) - 1u;
}

VkFence fence_at(std::uint32_t index)
{
    return reinterpret_cast<VkFence>(static_cast<std::uintptr_t>(index) + 1u);
}

VkDevice device_of(std::uint64_t number)
{
    return reinterpret_cast<VkDevice>(number);
}

constexpr std::uint64_t device = 0x1000u;
constexpr std::uint64_t other_device = 0x2000u;
constexpr std::uint64_t queue = 0x3000u;

struct Rig {
    Rig()
    {
        driver = FakeDriver{};
        timeline_driver = TimelineDriver{};
    }

    std::uint64_t stamped(std::uint64_t on = device, std::uint64_t on_queue = queue)
    {
        const std::uint64_t mark = progress.reserve(on);
        VkSemaphore         semaphore = VK_NULL_HANDLE;
        std::uint64_t       value = 0u;
        if (mark == 0u || !progress.timeline(on, on_queue, semaphore, value)) return 0u;
        progress.commit_timeline(mark, on_queue, value);
        return mark;
    }
    void reach(std::uint32_t index, std::uint64_t counter) { timeline_driver.timelines[index].counter = counter; }

    std::uint64_t submit(std::uint64_t on = device)
    {
        const std::uint64_t mark = progress.reserve(on);
        if (mark != 0u) progress.commit(mark, queue);
        return mark;
    }
    void signal_oldest()
    {
        for (std::uint32_t index = 0u; index < driver.made; index++)
            if (driver.fences[index].alive && !driver.fences[index].signalled) {
                driver.fences[index].signalled = true;
                return;
            }
    }
    void signal_all()
    {
        for (std::uint32_t index = 0u; index < driver.made; index++) driver.fences[index].signalled = true;
    }

    av::FailingBlocks        blocks;
    av::VulkanSubmitProgress progress{blocks};
};

}

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice owner, const VkFenceCreateInfo *, const VkAllocationCallbacks *,
                                             VkFence *fence)
{
    if (driver.create_fails || driver.made == most_fences) return VK_ERROR_OUT_OF_HOST_MEMORY;
    driver.fences[driver.made] = FakeFence{owner, true, false, false};
    *fence = fence_at(driver.made++);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice, VkFence fence, const VkAllocationCallbacks *)
{
    driver.fences[index_of(fence)].alive = false;
    driver.destroyed++;
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice, uint32_t count, const VkFence *fences)
{
    for (uint32_t at = 0u; at < count; at++) driver.fences[index_of(fences[at])].signalled = false;
    driver.resets++;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence fence)
{
    driver.polls++;
    const FakeFence &state = driver.fences[index_of(fence)];
    if (state.lost) return VK_ERROR_DEVICE_LOST;
    return state.signalled ? VK_SUCCESS : VK_NOT_READY;
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice, uint32_t, const VkFence *fences, VkBool32, uint64_t timeout)
{
    driver.waits++;
    driver.last_wait_ns = timeout;
    const FakeFence &state = driver.fences[index_of(fences[0])];
    if (state.lost) return VK_ERROR_DEVICE_LOST;
    return state.signalled ? VK_SUCCESS : VK_TIMEOUT;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice, const VkSemaphoreCreateInfo *, const VkAllocationCallbacks *,
                                                 VkSemaphore *semaphore)
{
    if (timeline_driver.create_fails || timeline_driver.made == most_timelines) return VK_ERROR_OUT_OF_HOST_MEMORY;
    timeline_driver.timelines[timeline_driver.made] = FakeTimeline{true, 0u};
    *semaphore = reinterpret_cast<VkSemaphore>(static_cast<std::uintptr_t>(timeline_driver.made++) + 1u);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice, VkSemaphore semaphore, const VkAllocationCallbacks *)
{
    timeline_of(semaphore).alive = false;
    timeline_driver.destroyed++;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetSemaphoreCounterValue(VkDevice, VkSemaphore semaphore, uint64_t *value)
{
    timeline_driver.reads++;
    if (timeline_driver.lose) return VK_ERROR_DEVICE_LOST;
    *value = timeline_of(semaphore).counter;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice, const VkSemaphoreWaitInfo *info, uint64_t timeout)
{
    timeline_driver.waits++;
    timeline_driver.last_wait_ns = timeout;
    if (timeline_driver.lose) return VK_ERROR_DEVICE_LOST;
    for (uint32_t at = 0u; at < info->semaphoreCount; at++)
        if (timeline_of(info->pSemaphores[at]).counter < info->pValues[at]) return VK_TIMEOUT;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice)
{
    driver.idles++;
    return driver.idle_fails ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue, uint32_t, const VkSubmitInfo *, VkFence fence)
{
    driver.submits++;
    driver.last_submitted = fence;
    if (driver.submit_lost) return VK_ERROR_DEVICE_LOST;
    return driver.submit_fails ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
}

}

TEST(vulkan_submit_progress, a_pending_submission_holds_the_device_back_until_its_fence_signals)
{ Rig rig;
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.submit(), 2u);
  CHECK_EQ(rig.progress.marked(), 2u);
  CHECK_EQ(driver.submits, 2u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  driver.fences[0].signalled = true;
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 1u);
  rig.signal_all();
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 2u);
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_submit_progress, a_device_with_no_pending_work_is_not_held_back_by_another_device_s_work)
{ Rig rig;
  CHECK_EQ(rig.submit(device), 1u);
  CHECK_EQ(rig.submit(other_device), 2u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(rig.progress.reached(other_device), 1u);
  driver.fences[0].signalled = true;
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 2u);
  CHECK_EQ(rig.progress.reached(other_device), 1u); }

TEST(vulkan_submit_progress, the_fences_are_polled_once_per_poll_however_often_progress_is_asked)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  rig.progress.begin_poll();
  static_cast<void>(rig.progress.reached(device));
  const std::uint32_t polled = driver.polls;
  for (std::uint32_t asked = 0u; asked < 10u; asked++) static_cast<void>(rig.progress.reached(device));
  CHECK_EQ(driver.polls, polled);
  driver.fences[0].signalled = true;
  CHECK_EQ(rig.progress.reached(device), 0u);
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 1u); }

TEST(vulkan_submit_progress, a_settled_fence_is_reset_and_reused_for_the_next_submission)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  rig.signal_all();
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 1u);
  CHECK_EQ(driver.resets, 1u);
  CHECK_EQ(rig.submit(), 2u);
  CHECK_EQ(driver.made, 1u); }

TEST(vulkan_submit_progress, no_fence_for_a_submission_refuses_the_reservation_and_gives_no_mark)
{ Rig rig;
  driver.create_fails = true;
  CHECK_EQ(rig.progress.reserve(device), 0u);
  CHECK_EQ(rig.progress.marked(), 0u);
  CHECK_EQ(driver.submits, 0u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  driver.create_fails = false;
  CHECK_EQ(rig.submit(), 1u); }

TEST(vulkan_submit_progress, a_reservation_gives_the_device_a_pending_mark_before_the_real_submit_and_a_cancel_gives_it_back)
{ Rig rig;
  const std::uint64_t mark = rig.progress.reserve(device);
  CHECK_EQ(mark, 1u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(driver.submits, 0u);
  rig.progress.cancel(mark);
  CHECK_EQ(rig.progress.reached(device), 1u);
  CHECK(rig.progress.wait_idle(device));
  rig.progress.cancel(mark);
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_submit_progress, progress_read_before_a_wait_is_read_again_after_it)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  rig.signal_all();
  CHECK(rig.progress.wait_idle(device));
  CHECK_EQ(rig.progress.reached(device), 1u);
  CHECK_EQ(rig.submit(), 2u);
  CHECK_EQ(rig.progress.reached(device), 1u);
  rig.signal_all();
  const std::uint64_t marks[1] = {2u};
  CHECK(rig.progress.wait_marks(device, marks, 1u));
  CHECK_EQ(rig.progress.reached(device), 2u); }

TEST(vulkan_submit_progress, progress_read_for_one_device_is_not_taken_for_another)
{ Rig rig;
  CHECK_EQ(rig.submit(device), 1u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(rig.progress.reached(other_device), 1u);
  CHECK_EQ(rig.progress.reached(device), 0u); }

TEST(vulkan_submit_progress, a_submission_whose_fence_cannot_be_queued_holds_its_device_back_until_the_next_poll_queues_it)
{ Rig rig;
  driver.submit_fails = true;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.progress.stuck(device), 1u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(rig.submit(), 2u);
  rig.signal_all();
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(rig.progress.stuck(device), 2u);
  CHECK_EQ(rig.progress.reached(other_device), 2u);
  for (std::uint32_t index = 0u; index < driver.made; index++) driver.fences[index].signalled = false;
  driver.submit_fails = false;
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(rig.progress.stuck(device), 0u);
  rig.signal_all();
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 2u);
  CHECK(rig.progress.wait_idle(device));
  CHECK_EQ(driver.idles, 0u);
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_submit_progress, a_wait_for_a_submission_whose_fence_cannot_be_queued_retries_it_and_never_waits_for_the_whole_device)
{ Rig rig;
  driver.submit_fails = true;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.progress.stuck(device), 1u);
  CHECK(!rig.progress.wait_idle(device));
  CHECK_EQ(driver.idles, 0u);
  CHECK_EQ(rig.progress.stuck(device), 1u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  driver.submit_fails = false;
  CHECK(!rig.progress.wait_idle(device));
  CHECK_EQ(rig.progress.stuck(device), 0u);
  rig.signal_all();
  CHECK(rig.progress.wait_idle(device));
  CHECK_EQ(driver.idles, 0u);
  CHECK_EQ(rig.progress.reached(device), 1u);
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_submit_progress, a_wait_for_a_device_with_many_unfinished_submissions_shares_one_bounded_budget)
{ Rig rig;
  for (std::uint64_t mark = 1u; mark <= 3u; mark++) CHECK_EQ(rig.submit(), mark);
  CHECK(!rig.progress.wait_idle(device));
  CHECK_EQ(driver.waits, 3u);
  CHECK(driver.last_wait_ns <= 5000000000u);
  CHECK_EQ(driver.idles, 0u);
  const std::uint64_t marks[2] = {1u, 3u};
  CHECK(!rig.progress.wait_marks(device, marks, 2u));
  CHECK(driver.last_wait_ns <= 5000000000u);
  CHECK_EQ(driver.idles, 0u); }

TEST(vulkan_submit_progress, forgetting_a_device_never_waits_for_its_unfinished_fences)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.submit(), 2u);
  driver.fences[0].signalled = true;
  const std::uint32_t waits = driver.waits;
  rig.progress.forget(device_of(device));
  CHECK_EQ(driver.waits, waits);
  CHECK_EQ(driver.idles, 0u);
  CHECK(!driver.fences[0].alive);
  CHECK(driver.fences[1].alive); }

TEST(vulkan_submit_progress, a_wait_for_marks_waits_for_those_submissions_only_and_not_for_earlier_or_later_ones)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.submit(), 2u);
  CHECK_EQ(rig.submit(), 3u);
  driver.fences[1].signalled = true;
  const std::uint32_t waited = driver.waits;
  const std::uint64_t marks[1] = {2u};
  CHECK(rig.progress.wait_marks(device, marks, 1u));
  CHECK_EQ(driver.waits - waited, 1u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  const std::uint64_t unfinished[2] = {2u, 3u};
  CHECK(!rig.progress.wait_marks(device, unfinished, 2u));
  CHECK(rig.progress.wait_marks(device, marks, 0u)); }

TEST(vulkan_submit_progress, a_wait_for_marks_leaves_other_devices_alone)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.submit(other_device), 2u);
  driver.fences[0].signalled = true;
  const std::uint64_t marks[2] = {1u, 2u};
  CHECK(rig.progress.wait_marks(device, marks, 2u));
  CHECK_EQ(driver.waits, 1u); }

TEST(vulkan_submit_progress, a_queue_that_reports_the_device_lost_when_the_fence_is_retried_keeps_the_work_unfinished)
{ Rig rig;
  driver.submit_fails = true;
  CHECK_EQ(rig.submit(), 1u);
  driver.submit_lost = true;
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK(rig.progress.lost());
  CHECK(!rig.progress.wait_idle(device));
  CHECK_EQ(rig.progress.reached(device), 0u); }

TEST(vulkan_submit_progress, a_hundred_and_twenty_eight_pending_submissions_make_the_next_wait_for_the_oldest_and_refuse_when_it_times_out)
{ Rig rig;
  for (std::uint32_t index = 0u; index < 128u; index++) CHECK_EQ(rig.submit(), index + 1u);
  const std::uint32_t waited = driver.waits;
  CHECK_EQ(rig.progress.reserve(device), 0u);
  CHECK(driver.waits > waited);
  CHECK_EQ(rig.progress.marked(), 128u);
  CHECK_EQ(driver.submits, 128u);
  driver.fences[0].signalled = true;
  CHECK_EQ(rig.progress.reserve(device), 129u);
  CHECK_EQ(driver.made, 128u);
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_submit_progress, waiting_for_a_device_succeeds_only_when_every_fence_of_it_signals)
{ Rig rig;
  CHECK_EQ(rig.submit(device), 1u);
  CHECK_EQ(rig.submit(device), 2u);
  CHECK_EQ(rig.submit(other_device), 3u);
  driver.fences[0].signalled = true;
  CHECK(!rig.progress.wait_idle(device));
  CHECK_EQ(rig.progress.reached(device), 1u);
  driver.fences[1].signalled = true;
  CHECK(rig.progress.wait_idle(device));
  CHECK_EQ(rig.progress.reached(device), 3u);
  CHECK(!rig.progress.wait_idle(other_device));
  CHECK_EQ(rig.progress.reached(other_device), 2u); }

TEST(vulkan_submit_progress, a_wait_that_finds_the_device_lost_while_retrying_a_fence_is_not_idle_even_if_the_device_then_answers_idle)
{ Rig rig;
  driver.submit_fails = true;
  CHECK_EQ(rig.submit(), 1u);
  driver.submit_fails = false;
  driver.submit_lost = true;
  CHECK(!rig.progress.wait_idle(device));
  CHECK(rig.progress.lost());
  CHECK_EQ(rig.progress.reached(device), 0u); }

TEST(vulkan_submit_progress, a_lost_device_s_work_never_counts_as_done_for_the_waits_the_polls_or_the_drain)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.submit(), 2u);
  CHECK(!rig.progress.lost());
  driver.fences[0].lost = true;
  CHECK(!rig.progress.wait_idle(device));
  CHECK(rig.progress.lost());
  CHECK_EQ(rig.progress.reached(device), 0u);
  driver.fences[1].lost = true;
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK(!rig.progress.wait_idle(device));
  const std::uint64_t marks[1] = {2u};
  CHECK(!rig.progress.wait_marks(device, marks, 1u));
  av::GenerousBudget budget;
  CHECK(!rig.progress.drain(device, budget.budget()));
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_submit_progress, a_reset_forgets_a_loss_and_every_slot_so_nothing_of_it_reaches_the_next_session)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.submit(other_device), 2u);
  driver.fences[0].lost = true;
  CHECK(!rig.progress.wait_idle(device));
  CHECK(rig.progress.lost());
  rig.progress.reset();
  CHECK(!rig.progress.lost());
  CHECK_EQ(rig.progress.reached(device), rig.progress.marked());
  CHECK_EQ(rig.progress.reached(other_device), rig.progress.marked());
  CHECK(rig.progress.wait_idle(device));
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_timeline_progress, a_reset_forgets_a_timeline_s_loss_and_its_lines)
{ Rig rig;
  CHECK(rig.progress.enable_timelines(device_of(device)));
  CHECK_EQ(rig.stamped(), 1u);
  timeline_driver.lose = true;
  rig.progress.begin_poll();
  static_cast<void>(rig.progress.reached(device));
  CHECK(rig.progress.lost());
  rig.progress.reset();
  CHECK(!rig.progress.lost());
  CHECK(!rig.progress.timelined(device));
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_submit_progress, a_lost_device_s_fences_are_leaked_when_it_is_forgotten)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  driver.fences[0].lost = true;
  CHECK(!rig.progress.wait_idle(device));
  rig.progress.forget(device_of(device));
  CHECK_EQ(driver.destroyed, 0u);
  CHECK(driver.fences[0].alive); }

TEST(vulkan_submit_progress, forgetting_a_device_destroys_its_fences_once_they_are_idle_and_leaks_them_when_they_are_not)
{ Rig rig;
  CHECK_EQ(rig.submit(device), 1u);
  CHECK_EQ(rig.submit(other_device), 2u);
  driver.fences[0].signalled = true;
  rig.progress.forget(device_of(device));
  CHECK_EQ(driver.destroyed, 1u);
  CHECK(!driver.fences[0].alive);
  rig.progress.forget(device_of(other_device));
  CHECK_EQ(driver.destroyed, 1u);
  CHECK(driver.fences[1].alive);
  CHECK_EQ(rig.progress.reached(other_device), 2u);
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_submit_progress, a_slot_taken_over_by_another_device_gets_a_fence_of_that_device)
{ Rig rig;
  CHECK_EQ(rig.submit(device), 1u);
  rig.signal_all();
  rig.progress.begin_poll();
  static_cast<void>(rig.progress.reached(device));
  CHECK_EQ(rig.submit(other_device), 2u);
  CHECK_EQ(driver.destroyed, 1u);
  CHECK_EQ(driver.made, 2u);
  CHECK(driver.fences[1].device == device_of(other_device)); }

TEST(vulkan_submit_progress, a_drain_waits_for_the_device_s_slots_no_longer_than_its_budget_and_says_when_they_did_not_finish)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.submit(other_device), 2u);
  av::MonotonicClock clock;
  av::TeardownBudget budget(clock, 300u * 1000u * 1000u);
  CHECK(!rig.progress.drain(device, budget));
  CHECK_EQ(driver.waits, 1u);
  CHECK(driver.last_wait_ns <= 300u * 1000u * 1000u);
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_submit_progress, a_drain_of_finished_work_is_done_and_leaves_other_devices_alone)
{ Rig rig;
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(rig.submit(other_device), 2u);
  driver.fences[0].signalled = true;
  av::MonotonicClock clock;
  av::TeardownBudget budget(clock, 300u * 1000u * 1000u);
  CHECK(rig.progress.drain(device, budget));
  CHECK_EQ(driver.waits, 1u);
  CHECK(rig.progress.reached(other_device) == 1u); }

TEST(vulkan_submit_progress, a_drain_never_blocks_on_a_submission_that_could_not_be_queued)
{ Rig rig;
  driver.submit_fails = true;
  CHECK_EQ(rig.submit(), 1u);
  av::MonotonicClock clock;
  av::TeardownBudget budget(clock, 300u * 1000u * 1000u);
  CHECK(!rig.progress.drain(device, budget));
  CHECK_EQ(driver.idles, 0u); }

TEST(vulkan_timeline_progress, a_device_without_timelines_keeps_the_fenced_path)
{ Rig rig;
  VkSemaphore   semaphore = VK_NULL_HANDLE;
  std::uint64_t value = 0u;
  CHECK(!rig.progress.timelined(device));
  CHECK(!rig.progress.timeline(device, queue, semaphore, value));
  CHECK_EQ(rig.submit(), 1u);
  CHECK_EQ(driver.submits, 1u); }

TEST(vulkan_timeline_progress, submissions_cost_no_fence_and_no_extra_submit_and_pass_in_queue_order)
{ Rig rig;
  CHECK(rig.progress.enable_timelines(device_of(device)));
  CHECK(rig.progress.timelined(device));
  CHECK_EQ(rig.stamped(), 1u);
  CHECK_EQ(rig.stamped(), 2u);
  CHECK_EQ(rig.stamped(), 3u);
  CHECK_EQ(driver.submits, 0u);
  CHECK_EQ(driver.made, 0u);
  CHECK_EQ(timeline_driver.made, 1u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  rig.reach(0u, 2u);
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 2u);
  rig.reach(0u, 3u);
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 3u);
  CHECK(rig.progress.invariants_hold()); }

TEST(vulkan_timeline_progress, there_is_no_cap_on_the_submissions_in_flight)
{ Rig rig;
  CHECK(rig.progress.enable_timelines(device_of(device)));
  for (std::uint64_t at = 1u; at <= 1000u; at++) CHECK_EQ(rig.stamped(), at);
  CHECK_EQ(rig.progress.reached(device), 0u);
  rig.reach(0u, 1000u);
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 1000u); }

TEST(vulkan_timeline_progress, the_oldest_unfinished_queue_holds_the_device_back_and_each_poll_reads_each_queue_once)
{ Rig rig;
  CHECK(rig.progress.enable_timelines(device_of(device)));
  CHECK_EQ(rig.stamped(device, queue), 1u);
  CHECK_EQ(rig.stamped(device, queue + 8u), 2u);
  CHECK_EQ(rig.stamped(device, queue + 8u), 3u);
  rig.reach(1u, 2u);
  rig.progress.begin_poll();
  timeline_driver.reads = 0u;
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(rig.progress.reached(device), 0u);
  CHECK_EQ(timeline_driver.reads, 2u);
  rig.reach(0u, 1u);
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 3u); }

TEST(vulkan_timeline_progress, a_reserved_but_uncommitted_mark_holds_the_device_back_until_it_is_cancelled)
{ Rig rig;
  CHECK(rig.progress.enable_timelines(device_of(device)));
  const std::uint64_t parked = rig.progress.reserve(device);
  CHECK_EQ(rig.stamped(), 2u);
  rig.reach(0u, 1u);
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), parked - 1u);
  CHECK(!rig.progress.wait_idle(device));
  rig.progress.cancel(parked);
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 2u); }

TEST(vulkan_timeline_progress, waiting_for_marks_waits_on_the_queue_value_of_the_newest_named_mark)
{ Rig rig;
  CHECK(rig.progress.enable_timelines(device_of(device)));
  CHECK_EQ(rig.stamped(), 1u);
  CHECK_EQ(rig.stamped(), 2u);
  CHECK_EQ(rig.stamped(), 3u);
  const std::uint64_t marks[] = {1u, 2u};
  CHECK(!rig.progress.wait_marks(device, marks, 2u));
  CHECK_EQ(timeline_driver.waits, 1u);
  rig.reach(0u, 2u);
  CHECK(rig.progress.wait_marks(device, marks, 2u));
  rig.progress.begin_poll();
  CHECK_EQ(rig.progress.reached(device), 2u); }

TEST(vulkan_timeline_progress, a_drain_waits_no_longer_than_its_budget_and_idle_work_is_drained)
{ Rig rig;
  CHECK(rig.progress.enable_timelines(device_of(device)));
  CHECK_EQ(rig.stamped(), 1u);
  av::MonotonicClock clock;
  av::TeardownBudget budget(clock, 300u * 1000u * 1000u);
  CHECK(!rig.progress.drain(device, budget));
  CHECK(timeline_driver.last_wait_ns <= 300u * 1000u * 1000u);
  rig.reach(0u, 1u);
  av::TeardownBudget again(clock, 300u * 1000u * 1000u);
  CHECK(rig.progress.drain(device, again)); }

TEST(vulkan_timeline_progress, a_lost_device_is_reported_and_a_failed_timeline_is_refused_not_faked)
{ Rig rig;
  CHECK(rig.progress.enable_timelines(device_of(device)));
  CHECK_EQ(rig.stamped(), 1u);
  timeline_driver.lose = true;
  rig.progress.begin_poll();
  static_cast<void>(rig.progress.reached(device));
  CHECK(rig.progress.lost());
  Rig fresh;
  CHECK(fresh.progress.enable_timelines(device_of(device)));
  timeline_driver.create_fails = true;
  CHECK_EQ(fresh.stamped(), 0u);
  fresh.progress.cancel(1u);
  CHECK_EQ(fresh.progress.reached(device), 1u); }

TEST(vulkan_timeline_progress, forgetting_a_device_destroys_its_idle_timelines_and_drops_its_marks)
{ Rig rig;
  CHECK(rig.progress.enable_timelines(device_of(device)));
  CHECK_EQ(rig.stamped(), 1u);
  rig.reach(0u, 1u);
  rig.progress.forget(device_of(device));
  CHECK_EQ(timeline_driver.destroyed, 1u);
  CHECK(!rig.progress.timelined(device));
  CHECK(rig.progress.invariants_hold()); }

namespace {

struct TimelinesRig {
    TimelinesRig() { timeline_driver = TimelineDriver{}; }

    bool issue(std::uint64_t mark, std::uint64_t on_queue)
    {
        VkSemaphore   semaphore = VK_NULL_HANDLE;
        std::uint64_t value = 0u;
        return timelines.open(mark, device) == av::Status::ok &&
               timelines.acquire(device, on_queue, semaphore, value) && timelines.commit(mark, on_queue, value);
    }

    av::FailingBlocks        blocks;
    av::VulkanQueueTimelines timelines{blocks};
};

}

TEST(vulkan_queue_timelines, settling_marks_waits_for_the_newest_value_each_queue_needs_for_them_and_nothing_else)
{ TimelinesRig rig;
  CHECK(rig.timelines.enable(device_of(device)) == av::Status::ok);
  CHECK(rig.issue(1u, queue));
  CHECK(rig.issue(2u, queue));
  CHECK(rig.issue(3u, queue + 8u));
  const std::uint64_t first[] = {2u};
  CHECK(!rig.timelines.settle_marks(device, first, 1u, 7u));
  CHECK_EQ(timeline_driver.waits, 1u);
  CHECK_EQ(timeline_driver.last_wait_ns, 7u);
  timeline_of(reinterpret_cast<VkSemaphore>(std::uintptr_t{1u})).counter = 2u;
  CHECK(rig.timelines.settle_marks(device, first, 1u, 7u));
  CHECK_EQ(timeline_driver.waits, 2u);
  CHECK_EQ(rig.timelines.floor(device, 100u), 2u);
  CHECK(rig.timelines.invariants_hold()); }

TEST(vulkan_queue_timelines, settling_a_mark_still_open_refuses_without_waiting_and_settling_unknown_marks_waits_for_nothing)
{ TimelinesRig rig;
  CHECK(rig.timelines.enable(device_of(device)) == av::Status::ok);
  CHECK(rig.issue(1u, queue));
  CHECK(rig.timelines.open(2u, device) == av::Status::ok);
  const std::uint64_t open[] = {2u};
  CHECK(!rig.timelines.settle_marks(device, open, 1u, 7u));
  CHECK_EQ(timeline_driver.waits, 0u);
  CHECK(rig.timelines.settle_marks(other_device, open, 1u, 7u));
  const std::uint64_t unknown[] = {9u};
  CHECK(rig.timelines.settle_marks(device, unknown, 1u, 7u));
  CHECK_EQ(timeline_driver.waits, 0u); }

TEST(vulkan_queue_timelines, a_settle_that_finds_the_device_lost_fails_and_reports_it)
{ TimelinesRig rig;
  CHECK(rig.timelines.enable(device_of(device)) == av::Status::ok);
  CHECK(rig.issue(1u, queue));
  timeline_driver.lose = true;
  const std::uint64_t marks[] = {1u};
  CHECK(!rig.timelines.settle_marks(device, marks, 1u, 7u));
  CHECK(rig.timelines.lost()); }

TEST(vulkan_queue_timelines, a_reset_forgets_a_loss_and_every_line_open_mark_and_pending_value)
{ TimelinesRig rig;
  CHECK(rig.timelines.enable(device_of(device)) == av::Status::ok);
  CHECK(rig.issue(1u, queue));
  CHECK(rig.timelines.open(2u, device) == av::Status::ok);
  timeline_driver.lose = true;
  const std::uint64_t marks[] = {1u};
  CHECK(!rig.timelines.settle_marks(device, marks, 1u, 7u));
  CHECK(rig.timelines.lost());
  rig.timelines.reset();
  CHECK(!rig.timelines.lost());
  CHECK(!rig.timelines.enabled(device));
  CHECK(!rig.timelines.owns(device));
  CHECK_EQ(rig.timelines.floor(device, 100u), 100u);
  CHECK(rig.timelines.invariants_hold()); }
