#include "core/platform/poll_clock.hpp"
#include "executor/gpu_work_window.hpp"
#include "executor/opencl/cl_guest_queue_wait.hpp"
#include "executor/opencl/cl_queue_wait.hpp"
#include "executor/opencl/cl_user_events.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <CL/cl.h>
#include <cstdint>

namespace {

constexpr std::uint64_t window = av::GpuWorkWindow::wait_nanoseconds;
constexpr std::uint64_t never = ~std::uint64_t{0};

class StepClock final : public av::PollClock {
public:
    std::uint64_t now_nanoseconds() const override
    {
        now_ += reading_step;
        return now_;
    }
    void pause(std::uint64_t nanoseconds) override { now_ += nanoseconds; }

    static constexpr std::uint64_t reading_step = 100000u;
    mutable std::uint64_t          now_ = 1u;
};

StepClock *clock_now = nullptr;

struct FakeEvent {
    std::uint64_t done_at = 0u;
    cl_int        unset_status = CL_RUNNING;
    int           references = 1;
    int           polls = 0;
    bool          was_set = false;
};

FakeEvent &fake(cl_event event) { return *reinterpret_cast<FakeEvent *>(event); }
cl_event   as_event(FakeEvent &event) { return reinterpret_cast<cl_event>(&event); }

struct Rig {
    Rig() : clock(), platform(), queue_wait(clock), gates(platform), wait(queue_wait, gates) { clock_now = &clock; }
    ~Rig() { clock_now = nullptr; }
    Rig(const Rig &) = delete;
    Rig &operator=(const Rig &) = delete;

    StepClock             clock;
    av::MockPlatform      platform;
    av::ClQueueWait       queue_wait;
    av::ClUserEvents      gates;
    av::ClGuestQueueWait  wait;
};

}

extern "C" cl_int clGetEventInfo(cl_event event, cl_event_info, size_t, void *value, size_t *)
{
    FakeEvent &known = fake(event);
    known.polls++;
    const bool done = clock_now != nullptr && clock_now->now_ >= known.done_at;
    *static_cast<cl_int *>(value) = done ? CL_COMPLETE : known.unset_status;
    return CL_SUCCESS;
}

extern "C" cl_int clRetainEvent(cl_event event)
{
    fake(event).references++;
    return CL_SUCCESS;
}

extern "C" cl_int clReleaseEvent(cl_event event)
{
    fake(event).references--;
    return CL_SUCCESS;
}

extern "C" cl_int clSetUserEventStatus(cl_event event, cl_int)
{
    fake(event).was_set = true;
    return CL_SUCCESS;
}

TEST(cl_guest_queue_wait, an_event_the_gpu_already_ran_is_reached_at_the_first_look)
{ Rig rig;
  FakeEvent ran;
  CHECK(rig.wait.reached(as_event(ran)));
  CHECK_EQ(ran.polls, 1);
  CHECK_EQ(ran.references, 1); }

TEST(cl_guest_queue_wait, with_no_user_event_unset_the_wait_outlasts_a_window_until_the_gpu_runs_the_event)
{ Rig rig;
  FakeEvent slow;
  slow.done_at = 3u * window;
  CHECK(rig.wait.reached(as_event(slow)));
  CHECK(rig.clock.now_ >= 3u * window);
  CHECK(rig.clock.now_ < 4u * window); }

TEST(cl_guest_queue_wait, behind_a_user_event_the_guest_has_not_set_the_wait_ends_unreached_after_one_window)
{ Rig rig;
  FakeEvent gate;
  gate.done_at = never;
  gate.unset_status = CL_SUBMITTED;
  rig.gates.track(as_event(gate));
  FakeEvent gated;
  gated.done_at = never;
  const std::uint64_t began = rig.clock.now_;
  CHECK(!rig.wait.reached(as_event(gated)));
  CHECK(rig.clock.now_ - began >= window);
  CHECK(rig.clock.now_ - began < 2u * window);
  CHECK_EQ(gated.references, 1);
  CHECK(!gate.was_set);
  rig.gates.settled(as_event(gate)); }

TEST(cl_guest_queue_wait, once_the_guest_sets_its_user_event_the_wait_runs_on_until_the_gpu_runs_the_event)
{ Rig rig;
  FakeEvent gate;
  gate.done_at = never;
  rig.gates.track(as_event(gate));
  rig.gates.settled(as_event(gate));
  FakeEvent slow;
  slow.done_at = 5u * window / 2u;
  CHECK(rig.wait.reached(as_event(slow)));
  CHECK(rig.clock.now_ >= slow.done_at);
  CHECK_EQ(gate.references, 1); }

TEST(cl_guest_queue_wait, an_event_the_gpu_runs_within_the_window_is_reached_though_a_user_event_is_unset)
{ Rig rig;
  FakeEvent gate;
  gate.done_at = never;
  gate.unset_status = CL_SUBMITTED;
  rig.gates.track(as_event(gate));
  FakeEvent quick;
  quick.done_at = window / 2u;
  CHECK(rig.wait.reached(as_event(quick)));
  rig.gates.settled(as_event(gate)); }
