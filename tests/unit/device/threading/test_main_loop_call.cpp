#include "device/threading/main_loop_call.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"

#include <cstdint>

using av::MainLoopCall;
using av::MockHost;
using av::Status;

namespace {

void count(void *runs)
{
    *static_cast<std::uint32_t *>(runs) += 1u;
}

struct Scheduler {
    MainLoopCall *call;
    std::uint32_t times;
};

void schedule_from_a_thread(void *context)
{
    Scheduler &scheduler = *static_cast<Scheduler *>(context);
    for (std::uint32_t index = 0u; index < scheduler.times; index++) scheduler.call->schedule();
}

}

TEST(main_loop_call, runs_once_on_the_main_loop_however_often_it_was_scheduled_before_it_ran)
{ MockHost      host;
  std::uint32_t runs = 0u;
  MainLoopCall  call(host);
  CHECK(!call.opened());
  CHECK_STATUS(call.open(&count, &runs), Status::ok);
  CHECK(call.opened());
  CHECK_STATUS(call.open(&count, &runs), Status::invalid_state);
  CHECK_EQ(host.live_main_loop_calls(), 1u);
  call.schedule();
  call.schedule();
  CHECK_EQ(runs, 0u);
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(runs, 1u);
  call.schedule();
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(runs, 2u);
  call.close();
  CHECK_EQ(host.live_main_loop_calls(), 0u); }

TEST(main_loop_call, a_thread_schedules_it_and_the_main_loop_runs_it)
{ MockHost      host;
  std::uint32_t runs = 0u;
  MainLoopCall  call(host);
  CHECK_STATUS(call.open(&count, &runs), Status::ok);
  Scheduler scheduler = {&call, 3u};
  void     *thread = nullptr;
  CHECK_STATUS(host.start_thread(&schedule_from_a_thread, &scheduler, thread), Status::ok);
  host.join_thread(thread);
  CHECK_EQ(runs, 0u);
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(runs, 1u); }

// The teardown race this class exists for: a thread scheduled the routine, and its owner went before the main loop
// came round. The routine must not run on what is gone, and nothing may be left with the host.
TEST(main_loop_call, closing_withdraws_a_run_still_owed)
{ MockHost      host;
  std::uint32_t runs = 0u;
  { MainLoopCall call(host);
    CHECK_STATUS(call.open(&count, &runs), Status::ok);
    call.schedule();
    call.close();
    CHECK(!call.opened());
    CHECK_EQ(host.withdrawn_main_loop_calls(), 1u);
    CHECK_EQ(host.run_main_loop(), 0u);
    call.schedule();
    CHECK_EQ(host.run_main_loop(), 0u);
    CHECK_STATUS(call.open(&count, &runs), Status::ok);
    call.schedule(); }
  CHECK_EQ(host.withdrawn_main_loop_calls(), 2u);
  CHECK_EQ(host.live_main_loop_calls(), 0u);
  CHECK_EQ(host.run_main_loop(), 0u);
  CHECK_EQ(runs, 0u); }

TEST(main_loop_call, a_host_with_no_room_for_it_opens_nothing)
{ MockHost      host;
  std::uint32_t runs = 0u;
  MainLoopCall  call(host);
  host.fail_main_loop_call_at(1u);
  CHECK_STATUS(call.open(&count, &runs), Status::no_memory);
  CHECK(!call.opened());
  call.schedule();
  call.close();
  CHECK_EQ(host.run_main_loop(), 0u);
  CHECK_EQ(host.live_main_loop_calls(), 0u);
  CHECK_STATUS(call.open(&count, &runs), Status::ok); }
