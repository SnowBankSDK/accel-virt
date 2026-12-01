#include "executor/monotonic_clock.hpp"
#include "executor/opencl/cl_drain_markers.hpp"
#include "executor/teardown_budget.hpp"
#include "harness/executor/generous_budget.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <CL/cl.h>
#include <cstdint>

using av::ClDrainMarkers;

namespace {

constexpr std::uint32_t most_markers = 8u;

struct FakeMarker {
    cl_command_queue queue = nullptr;
    cl_int           status = CL_COMPLETE;
    int              references = 0;
    bool             readable = true;
};

FakeMarker       markers[most_markers];
std::uint32_t    made = 0u;
std::uint32_t    flushes = 0u;
cl_int           marker_answer = CL_SUCCESS;
cl_int           next_status = CL_COMPLETE;

void forget_markers()
{
    for (FakeMarker &marker : markers) marker = FakeMarker();
    made = 0u;
    flushes = 0u;
    marker_answer = CL_SUCCESS;
    next_status = CL_COMPLETE;
}

cl_command_queue queue_at(std::uintptr_t number) { return reinterpret_cast<cl_command_queue>(number); }

FakeMarker &fake(cl_event event) { return *reinterpret_cast<FakeMarker *>(event); }

struct NoTime {
    NoTime() : clock(), budget(clock, 0u) {}
    av::MonotonicClock clock;
    av::TeardownBudget budget;
};

}

extern "C" cl_int clEnqueueMarkerWithWaitList(cl_command_queue queue, cl_uint, const cl_event *, cl_event *event)
{
    if (made == most_markers) return CL_OUT_OF_RESOURCES;
    if (marker_answer != CL_SUCCESS) return marker_answer;
    FakeMarker &marker = markers[made++];
    marker.queue = queue;
    marker.status = next_status;
    marker.references = 1;
    *event = reinterpret_cast<cl_event>(&marker);
    return CL_SUCCESS;
}

extern "C" cl_int clFlush(cl_command_queue)
{
    flushes++;
    return CL_SUCCESS;
}

extern "C" cl_int clGetEventInfo(cl_event event, cl_event_info what, size_t, void *value, size_t *)
{
    if (!fake(event).readable || what != CL_EVENT_COMMAND_EXECUTION_STATUS) return CL_INVALID_EVENT;
    *static_cast<cl_int *>(value) = fake(event).status;
    return CL_SUCCESS;
}

extern "C" cl_int clReleaseEvent(cl_event event)
{
    fake(event).references--;
    return CL_SUCCESS;
}

TEST(cl_drain_markers, a_queue_whose_marker_finished_is_settled_and_the_marker_let_go)
{ forget_markers();
  av::MockPlatform platform;
  ClDrainMarkers drains(platform);
  NoTime none;
  CHECK(drains.settle(queue_at(0x10u), 1u, none.clock, none.budget));
  CHECK_EQ(made, 1u);
  CHECK(markers[0].queue == queue_at(0x10u));
  CHECK_EQ(markers[0].references, 0);
  CHECK_EQ(flushes, 1u); }

TEST(cl_drain_markers, an_unfinished_marker_is_kept_past_the_budget_and_polled_again_without_a_new_one)
{ forget_markers();
  next_status = CL_RUNNING;
  av::MockPlatform platform;
  ClDrainMarkers drains(platform);
  NoTime none;
  CHECK(!drains.settle(queue_at(0x10u), 4u, none.clock, none.budget));
  CHECK_EQ(markers[0].references, 1);
  CHECK(!drains.settle(queue_at(0x10u), 4u, none.clock, none.budget));
  CHECK_EQ(made, 1u);
  markers[0].status = CL_COMPLETE;
  CHECK(drains.settle(queue_at(0x10u), 4u, none.clock, none.budget));
  CHECK_EQ(made, 1u);
  CHECK_EQ(markers[0].references, 0); }

TEST(cl_drain_markers, work_since_the_kept_marker_replaces_it_with_a_new_one)
{ forget_markers();
  next_status = CL_RUNNING;
  av::MockPlatform platform;
  ClDrainMarkers drains(platform);
  NoTime none;
  CHECK(!drains.settle(queue_at(0x10u), 4u, none.clock, none.budget));
  next_status = CL_COMPLETE;
  CHECK(drains.settle(queue_at(0x10u), 5u, none.clock, none.budget));
  CHECK_EQ(made, 2u);
  CHECK_EQ(markers[0].references, 0);
  CHECK_EQ(markers[1].references, 0); }

TEST(cl_drain_markers, each_queue_keeps_its_own_marker)
{ forget_markers();
  next_status = CL_RUNNING;
  av::MockPlatform platform;
  ClDrainMarkers drains(platform);
  NoTime none;
  CHECK(!drains.settle(queue_at(0x10u), 1u, none.clock, none.budget));
  CHECK(!drains.settle(queue_at(0x20u), 1u, none.clock, none.budget));
  markers[1].status = CL_COMPLETE;
  CHECK(drains.settle(queue_at(0x20u), 1u, none.clock, none.budget));
  CHECK(!drains.settle(queue_at(0x10u), 1u, none.clock, none.budget));
  CHECK_EQ(made, 2u);
  CHECK_EQ(markers[0].references, 1);
  CHECK_EQ(markers[1].references, 0); }

TEST(cl_drain_markers, a_marker_that_failed_or_cannot_be_read_counts_as_reached)
{ forget_markers();
  next_status = -14;
  av::MockPlatform platform;
  ClDrainMarkers drains(platform);
  NoTime none;
  CHECK(drains.settle(queue_at(0x10u), 1u, none.clock, none.budget));
  next_status = CL_RUNNING;
  CHECK(!drains.settle(queue_at(0x20u), 1u, none.clock, none.budget));
  markers[1].readable = false;
  CHECK(drains.settle(queue_at(0x20u), 1u, none.clock, none.budget));
  CHECK_EQ(markers[1].references, 0); }

TEST(cl_drain_markers, a_queue_that_refuses_a_marker_is_not_settled_and_holds_nothing)
{ forget_markers();
  marker_answer = CL_OUT_OF_RESOURCES;
  av::MockPlatform platform;
  ClDrainMarkers drains(platform);
  av::GenerousBudget budget;
  av::MonotonicClock clock;
  CHECK(!drains.settle(queue_at(0x10u), 1u, clock, budget.budget()));
  CHECK_EQ(made, 0u);
  CHECK_EQ(flushes, 0u); }

TEST(cl_drain_markers, a_marker_it_cannot_remember_is_let_go_and_the_queue_is_not_settled)
{ forget_markers();
  av::MockPlatform platform;
  ClDrainMarkers drains(platform);
  NoTime none;
  platform.fail_allocation_at(1u);
  CHECK(!drains.settle(queue_at(0x10u), 1u, none.clock, none.budget));
  CHECK_EQ(made, 1u);
  CHECK_EQ(markers[0].references, 0); }

TEST(cl_drain_markers, release_all_and_destruction_let_go_of_every_kept_marker)
{ forget_markers();
  next_status = CL_RUNNING;
  av::MockPlatform platform;
  {
      ClDrainMarkers drains(platform);
      NoTime none;
      CHECK(!drains.settle(queue_at(0x10u), 1u, none.clock, none.budget));
      CHECK(!drains.settle(queue_at(0x20u), 1u, none.clock, none.budget));
      drains.release_all();
      CHECK_EQ(markers[0].references, 0);
      CHECK_EQ(markers[1].references, 0);
      CHECK(!drains.settle(queue_at(0x30u), 1u, none.clock, none.budget));
      CHECK_EQ(made, 3u);
  }
  CHECK_EQ(markers[2].references, 0); }
