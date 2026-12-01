#include "core/log/driver_log.hpp"
#include "executor/executor_log.hpp"
#include "executor/monotonic_clock.hpp"
#include "executor/opencl/opencl_backend.hpp"
#include "executor/teardown_budget.hpp"
#include "harness/executor/generous_budget.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <CL/cl.h>
#include <cstdint>

namespace {

constexpr std::uint32_t most_marked = 16u;
constexpr std::uint32_t most_events = 600u;

struct FakeEvent {
    cl_int status = CL_COMPLETE;
    bool   user = false;
    int    retains = 0;
    cl_int set_to = 0;
    bool   was_set = false;
};

FakeEvent        events[most_events];
std::uint32_t    made_events = 0u;
cl_command_queue marked[most_marked];
std::uint32_t    marked_count = 0u;
cl_int           marker_answer = CL_SUCCESS;
cl_int           marker_status = CL_COMPLETE;
cl_int           set_answer = CL_SUCCESS;

void forget_marked()
{
    marked_count = 0u;
    marker_answer = CL_SUCCESS;
    marker_status = CL_COMPLETE;
    set_answer = CL_SUCCESS;
    made_events = 0u;
    for (FakeEvent &event : events) event = FakeEvent();
}

std::uint32_t times_marked(cl_command_queue queue)
{
    std::uint32_t times = 0u;
    for (std::uint32_t at = 0u; at < marked_count; at++)
        if (marked[at] == queue) times++;
    return times;
}

cl_command_queue fake_queue(std::uintptr_t number) { return reinterpret_cast<cl_command_queue>(number); }

FakeEvent *as_event(cl_event event) { return reinterpret_cast<FakeEvent *>(event); }

av::RecordingLog sink;
av::ExecutorLog  executor_log(sink);

}

extern "C" cl_int clEnqueueMarkerWithWaitList(cl_command_queue queue, cl_uint, const cl_event *, cl_event *event)
{
    if (marked_count < most_marked) marked[marked_count++] = queue;
    if (marker_answer != CL_SUCCESS) return marker_answer;
    FakeEvent &made = events[made_events++];
    made.status = marker_status;
    *event = reinterpret_cast<cl_event>(&made);
    return CL_SUCCESS;
}

extern "C" cl_int clFlush(cl_command_queue) { return CL_SUCCESS; }

extern "C" cl_int clGetEventInfo(cl_event event, cl_event_info what, size_t, void *value, size_t *)
{
    if (what == CL_EVENT_COMMAND_EXECUTION_STATUS) *static_cast<cl_int *>(value) = as_event(event)->status;
    return CL_SUCCESS;
}

extern "C" cl_int clRetainEvent(cl_event event)
{
    as_event(event)->retains++;
    return CL_SUCCESS;
}

extern "C" cl_int clReleaseEvent(cl_event event)
{
    as_event(event)->retains--;
    return CL_SUCCESS;
}

extern "C" cl_event clCreateUserEvent(cl_context, cl_int *error)
{
    FakeEvent &made = events[made_events++];
    made.status = CL_SUBMITTED;
    made.user = true;
    made.retains = 1;
    *error = CL_SUCCESS;
    return reinterpret_cast<cl_event>(&made);
}

extern "C" cl_int clSetUserEventStatus(cl_event event, cl_int status)
{
    if (set_answer != CL_SUCCESS) return set_answer;
    FakeEvent *const set = as_event(event);
    set->was_set = true;
    set->set_to = status;
    set->status = status;
    return CL_SUCCESS;
}

namespace av {
struct OpenClBackendProbe {
    static void borrow_queue(OpenClBackend &backend, void *queue) { backend.queue_ = queue; }
    static void submit(OpenClBackend &backend) { backend.ran_++; }
    static void lose(OpenClBackend &backend) { backend.lost_ = true; }
    static void keep(OpenClBackend &backend, clproto::HandleKind kind, void *object)
    {
        CHECK_STATUS(backend.hold(kind, object), Status::ok);
    }
};
}

using av::OpenClBackend;
using av::OpenClBackendProbe;
using av::clproto::HandleKind;

TEST(opencl_backend_drain, marks_nothing_for_a_backend_that_holds_no_queue)
{ forget_marked();
  OpenClBackend backend(executor_log.opencl());
  av::GenerousBudget budget;
  CHECK(backend.drain(budget.budget()));
  CHECK_EQ(marked_count, 0u); }

TEST(opencl_backend_drain, waits_on_the_queue_the_backend_made_and_every_queue_the_guest_holds_once_each)
{ forget_marked();
  OpenClBackend backend(executor_log.opencl());
  OpenClBackendProbe::borrow_queue(backend, fake_queue(0x1000u));
  OpenClBackendProbe::keep(backend, HandleKind::command_queue, fake_queue(0x2000u));
  OpenClBackendProbe::keep(backend, HandleKind::command_queue, fake_queue(0x3000u));
  av::GenerousBudget budget;
  CHECK(backend.drain(budget.budget()));
  CHECK_EQ(marked_count, 3u);
  CHECK_EQ(times_marked(fake_queue(0x1000u)), 1u);
  CHECK_EQ(times_marked(fake_queue(0x2000u)), 1u);
  CHECK_EQ(times_marked(fake_queue(0x3000u)), 1u);
  OpenClBackendProbe::borrow_queue(backend, nullptr); }

TEST(opencl_backend_drain, leaves_alone_every_held_object_that_is_not_a_command_queue)
{ forget_marked();
  OpenClBackend backend(executor_log.opencl());
  OpenClBackendProbe::keep(backend, HandleKind::mem, fake_queue(0x4000u));
  OpenClBackendProbe::keep(backend, HandleKind::context, fake_queue(0x5000u));
  OpenClBackendProbe::keep(backend, HandleKind::command_queue, fake_queue(0x6000u));
  av::GenerousBudget budget;
  CHECK(backend.drain(budget.budget()));
  CHECK_EQ(marked_count, 1u);
  CHECK_EQ(times_marked(fake_queue(0x6000u)), 1u);
  CHECK_EQ(times_marked(fake_queue(0x4000u)), 0u);
  CHECK_EQ(times_marked(fake_queue(0x5000u)), 0u); }

TEST(opencl_backend_drain, goes_on_to_the_next_queue_when_one_refuses_its_marker_and_reports_the_drain_unfinished)
{ forget_marked();
  marker_answer = CL_OUT_OF_RESOURCES;
  OpenClBackend backend(executor_log.opencl());
  OpenClBackendProbe::borrow_queue(backend, fake_queue(0x1000u));
  OpenClBackendProbe::keep(backend, HandleKind::command_queue, fake_queue(0x2000u));
  av::GenerousBudget budget;
  CHECK(!backend.drain(budget.budget()));
  CHECK_EQ(marked_count, 2u);
  OpenClBackendProbe::borrow_queue(backend, nullptr); }

TEST(opencl_backend_drain, a_queue_that_never_finishes_ends_the_drain_at_the_budget_and_reports_it_unfinished)
{ forget_marked();
  marker_status = CL_RUNNING;
  OpenClBackend backend(executor_log.opencl());
  OpenClBackendProbe::borrow_queue(backend, fake_queue(0x1000u));
  av::MonotonicClock clock;
  av::TeardownBudget budget(clock, 20u * 1000u * 1000u);
  const std::uint64_t started = clock.now_nanoseconds();
  CHECK(!backend.drain(budget));
  CHECK(clock.now_nanoseconds() - started < 1000u * 1000u * 1000u);
  CHECK_EQ(events[0].retains, 0);
  OpenClBackendProbe::borrow_queue(backend, nullptr); }

TEST(opencl_backend_drain, a_marker_that_had_not_finished_is_polled_on_the_next_attempt_and_no_new_one_is_queued)
{ forget_marked();
  marker_status = CL_RUNNING;
  OpenClBackend backend(executor_log.opencl());
  OpenClBackendProbe::borrow_queue(backend, fake_queue(0x1000u));
  av::MonotonicClock clock;
  av::TeardownBudget first(clock, 0u);
  CHECK(!backend.drain(first));
  CHECK_EQ(marked_count, 1u);
  av::TeardownBudget second(clock, 0u);
  CHECK(!backend.drain(second));
  CHECK_EQ(marked_count, 1u);
  events[0].status = CL_COMPLETE;
  av::TeardownBudget third(clock, 0u);
  CHECK(backend.drain(third));
  CHECK_EQ(marked_count, 1u);
  CHECK_EQ(events[0].retains, -1);
  OpenClBackendProbe::borrow_queue(backend, nullptr); }

TEST(opencl_backend_drain, work_enqueued_since_an_unfinished_marker_gets_a_new_marker_and_the_old_one_is_released)
{ forget_marked();
  marker_status = CL_RUNNING;
  OpenClBackend backend(executor_log.opencl());
  OpenClBackendProbe::borrow_queue(backend, fake_queue(0x1000u));
  av::MonotonicClock clock;
  av::TeardownBudget first(clock, 0u);
  CHECK(!backend.drain(first));
  OpenClBackendProbe::submit(backend);
  av::TeardownBudget second(clock, 0u);
  CHECK(!backend.drain(second));
  CHECK_EQ(marked_count, 2u);
  CHECK_EQ(events[0].retains, -1);
  events[1].status = CL_COMPLETE;
  av::TeardownBudget third(clock, 0u);
  CHECK(backend.drain(third));
  CHECK_EQ(marked_count, 2u);
  OpenClBackendProbe::borrow_queue(backend, nullptr); }

TEST(opencl_backend_drain, three_hundred_user_events_are_all_tracked_and_all_failed_by_a_drain)
{ forget_marked();
  OpenClBackend backend(executor_log.opencl());
  cl_int error = CL_INVALID_VALUE;
  constexpr std::uint32_t asked = 300u;
  for (std::uint32_t at = 0u; at < asked; at++) CHECK(backend.on_clCreateUserEvent(nullptr, &error) != nullptr);
  av::GenerousBudget budget;
  CHECK(backend.drain(budget.budget()));
  for (std::uint32_t at = 0u; at < asked; at++) {
      CHECK(events[at].was_set);
      CHECK_EQ(events[at].retains, 1);
  } }

TEST(opencl_backend_drain, on_clSetUserEventStatus_lets_go_of_an_event_the_guest_set_so_a_drain_fails_only_the_rest)
{ forget_marked();
  OpenClBackend backend(executor_log.opencl());
  cl_int error = CL_INVALID_VALUE;
  const cl_event set = backend.on_clCreateUserEvent(nullptr, &error);
  const cl_event left = backend.on_clCreateUserEvent(nullptr, &error);
  CHECK_EQ(as_event(set)->retains, 2);
  CHECK_EQ(backend.on_clSetUserEventStatus(set, CL_COMPLETE), CL_SUCCESS);
  CHECK_EQ(as_event(set)->retains, 1);
  CHECK_EQ(as_event(set)->set_to, CL_COMPLETE);
  av::GenerousBudget budget;
  CHECK(backend.drain(budget.budget()));
  CHECK_EQ(as_event(set)->set_to, CL_COMPLETE);
  CHECK_EQ(as_event(set)->retains, 1);
  CHECK_EQ(as_event(left)->set_to, CL_INVALID_OPERATION);
  CHECK_EQ(as_event(left)->retains, 1); }

TEST(opencl_backend_drain, a_status_the_icd_refused_keeps_the_event_tracked_and_the_drain_still_fails_it)
{ forget_marked();
  OpenClBackend backend(executor_log.opencl());
  cl_int error = CL_INVALID_VALUE;
  const cl_event refused = backend.on_clCreateUserEvent(nullptr, &error);
  set_answer = CL_INVALID_VALUE;
  CHECK_EQ(backend.on_clSetUserEventStatus(refused, 7), CL_INVALID_VALUE);
  set_answer = CL_SUCCESS;
  CHECK_EQ(as_event(refused)->retains, 2);
  CHECK(!as_event(refused)->was_set);
  av::GenerousBudget budget;
  CHECK(backend.drain(budget.budget()));
  CHECK_EQ(as_event(refused)->set_to, CL_INVALID_OPERATION);
  CHECK_EQ(as_event(refused)->retains, 1); }

TEST(opencl_backend_drain, a_lost_backend_with_a_queue_that_never_finishes_reports_the_drain_unfinished)
{ forget_marked();
  marker_status = CL_RUNNING;
  OpenClBackend backend(executor_log.opencl());
  OpenClBackendProbe::borrow_queue(backend, fake_queue(0x1000u));
  OpenClBackendProbe::lose(backend);
  av::MonotonicClock clock;
  av::TeardownBudget budget(clock, 20u * 1000u * 1000u);
  CHECK(backend.lost());
  CHECK(!backend.drain(budget));
  OpenClBackendProbe::borrow_queue(backend, nullptr); }

namespace {

constexpr std::uint32_t kill_steps = 11u;
constexpr std::uint32_t kill_points = 20u;

FakeEvent *newest_marker()
{
    for (std::uint32_t at = made_events; at > 0u; at--)
        if (!events[at - 1u].user) return &events[at - 1u];
    return nullptr;
}

void kill_step(OpenClBackend &backend, std::uint32_t index)
{
    cl_int error = CL_INVALID_VALUE;
    av::MonotonicClock clock;
    av::TeardownBudget none(clock, 0u);
    switch (index) {
    case 0u: case 3u: case 8u: CHECK(backend.on_clCreateUserEvent(nullptr, &error) != nullptr); break;
    case 1u: case 4u: case 9u: OpenClBackendProbe::submit(backend); break;
    case 2u: case 5u: case 10u: marker_status = CL_RUNNING; static_cast<void>(backend.drain(none)); break;
    case 6u: marker_status = CL_COMPLETE; if (newest_marker() != nullptr) newest_marker()->status = CL_COMPLETE; break;
    default: OpenClBackendProbe::submit(backend); static_cast<void>(backend.drain(none)); break;
    }
}

}

TEST(opencl_backend_drain, a_backend_killed_after_any_of_its_commands_lets_go_of_every_marker_and_fails_every_user_event)
{ std::uint32_t seed = 0x2545F491u;
  for (std::uint32_t point = 0u; point < kill_points; point++) {
      seed = seed * 1664525u + 1013904223u;
      const std::uint32_t killed_after = (seed >> 16u) % (kill_steps + 1u);
      forget_marked();
      {
          OpenClBackend backend(executor_log.opencl());
          OpenClBackendProbe::borrow_queue(backend, fake_queue(0x1000u));
          for (std::uint32_t index = 0u; index < killed_after; index++) kill_step(backend, index);
          av::MonotonicClock clock;
          av::TeardownBudget budget(clock, 0u);
          static_cast<void>(backend.drain(budget));
          OpenClBackendProbe::borrow_queue(backend, nullptr);
      }
      for (std::uint32_t at = 0u; at < made_events; at++) {
          if (events[at].user) CHECK(events[at].was_set);
          else CHECK_EQ(events[at].retains, -1);
      }
  } }
