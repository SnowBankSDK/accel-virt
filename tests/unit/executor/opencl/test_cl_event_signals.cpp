#include "core/support/object_storage.hpp"
#include "executor/opencl/cl_event_signals.hpp"
#include "executor/opencl/cl_lent_record.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "harness/platform/outliving_blocks.hpp"

#include <CL/cl.h>

#include <cstdint>
#include <pthread.h>
#include <sched.h>
#include <time.h>

using av::ClEventSignals;
using av::ClLentRecord;
using av::ClEventSignalsProbe;

namespace av {
struct ClLentRecordProbe {
    static void another_sessions_epoch(ClLentRecord &slot) { slot.carried_ += 1u; }
    static void given_back_by_the_host(ClLentRecord &slot) { slot.state_ = 0u; }
};

struct ClLentRecordsProbe {
    static ClLentRecord &slot(ClLentRecords &records, std::uint32_t index) { return *records.slots_.object().at(index); }
    static void the_host_runs_every_callback(ClLentRecords &records)
    { records.slots_.object().for_each([](std::uint32_t, ClLentRecord &record) {
          if (record.lent()) record.returned();
      }); }
};

struct ClEventSignalsProbe {
    static ClLentRecord &slot(ClEventSignals &signals, std::uint32_t index)
    { return ClLentRecordsProbe::slot(signals.registrations_, index); }
    static std::uint32_t made(const ClEventSignals &signals) { return signals.registrations_.made(); }
    static void the_host_runs_every_callback(ClEventSignals &signals)
    { ClLentRecordsProbe::the_host_runs_every_callback(signals.registrations_); }
    static void miscount(ClEventSignals &signals) { signals.taken_ += 1u; }
    static void an_epoch_of_nothing(ClEventSignals &signals) { signals.generation_ = 0u; }
    static std::uint64_t epoch_of(const ClEventSignals &signals) { return signals.generation_; }
};

}

namespace {
struct Woken {
    uint32_t count = 0u;
    void    *context = nullptr;
};

Woken woken;

void wake(void *context)
{
    ++woken.count;
    woken.context = context;
}

Woken other;

void wake_other(void *context)
{
    ++other.count;
    other.context = context;
}

void forget_wakes()
{
    woken.count = 0u;
    woken.context = nullptr;
    other.count = 0u;
    other.context = nullptr;
}

int device = 0;
int another_device = 0;

struct SetCallback {
    cl_event event = nullptr;
    cl_int   type = 0;
    void(CL_CALLBACK *notify)(cl_event, cl_int, void *) = nullptr;
    void    *user_data = nullptr;
    cl_int   answer = CL_SUCCESS;
    int      calls = 0;
};

SetCallback set_callback;

cl_event event_named(std::uintptr_t value) { return reinterpret_cast<cl_event>(value * 0x10u); }

constexpr std::uint32_t many = 500u;

}

extern "C" {

CL_API_ENTRY cl_int CL_API_CALL clSetEventCallback(cl_event event, cl_int type,
                                                   void(CL_CALLBACK *notify)(cl_event, cl_int, void *), void *user_data)
{ set_callback.calls++;
  if (set_callback.answer != CL_SUCCESS) return set_callback.answer;
  set_callback.event = event;
  set_callback.type = type;
  set_callback.notify = notify;
  set_callback.user_data = user_data;
  return CL_SUCCESS; }

}

TEST(cl_event_signals, a_new_collection_signals_nothing_and_is_bound_to_nothing)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  CHECK(!signals.bound());
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK_EQ(signals.signalled(), 0u);
  CHECK_EQ(signals.stale(), 0u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_registration_that_completes_wakes_the_device_once)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  CHECK(signals.bound());
  ClLentRecord *const registration = signals.take();
  CHECK(registration != nullptr);
  CHECK_EQ(signals.outstanding(), 1u);
  CHECK(signals.invariants_hold());
  registration->returned();
  CHECK_EQ(woken.count, 1u);
  CHECK(woken.context == &device);
  CHECK_EQ(signals.signalled(), 1u);
  CHECK_EQ(signals.stale(), 0u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_completed_registration_gives_its_slot_back)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *held[many] = {};
  for (ClLentRecord *&registration : held) registration = signals.take();
  CHECK(held[many - 1u] != nullptr);
  CHECK_EQ(signals.outstanding(), many);
  CHECK(signals.invariants_hold());
  for (ClLentRecord *registration : held) registration->returned();
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK_EQ(signals.signalled(), many);
  CHECK(!held[0]->lent());
  CHECK(signals.invariants_hold());
  held[0]->returned();
  CHECK_EQ(signals.stale(), 1u);
  CHECK_EQ(signals.outstanding(), 0u);
  for (ClLentRecord *&registration : held) registration = signals.take();
  CHECK(held[many - 1u] != nullptr);
  CHECK_EQ(signals.outstanding(), many);
  CHECK_EQ(ClEventSignalsProbe::made(signals), many);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, the_device_bound_last_is_the_one_woken)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const registration = signals.take();
  signals.bind(&wake_other, &another_device);
  registration->returned();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(other.count, 1u);
  CHECK(other.context == &another_device);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_callback_after_shutting_down_does_nothing_at_all)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const registration = signals.take();
  signals.shut_down();
  CHECK(!signals.bound());
  CHECK_EQ(signals.outstanding(), 0u);
  registration->returned();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.signalled(), 0u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_callback_from_a_session_before_this_one_does_nothing)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const older = signals.take();
  signals.shut_down();
  CHECK(older->lent());
  CHECK(signals.invariants_hold());
  signals.bind(&wake, &device);
  ClLentRecord *const newer = signals.take();
  CHECK(older != newer);
  CHECK_EQ(signals.outstanding(), 1u);
  older->returned();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK_EQ(signals.outstanding(), 1u);
  CHECK(newer->lent());
  CHECK(signals.invariants_hold());
  newer->returned();
  CHECK_EQ(woken.count, 1u);
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_slot_the_host_still_holds_is_taken_again_only_once_its_callback_has_run)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *older[3] = {};
  for (ClLentRecord *&registration : older) registration = signals.take();
  signals.shut_down();
  CHECK_EQ(signals.outstanding(), 0u);
  signals.bind(&wake, &device);
  ClLentRecord *const newer = signals.take();
  for (ClLentRecord *registration : older) CHECK(newer != registration);
  CHECK_EQ(ClEventSignalsProbe::made(signals), 4u);
  for (ClLentRecord *registration : older) registration->returned();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.stale(), 3u);
  CHECK_EQ(signals.outstanding(), 1u);
  CHECK(signals.invariants_hold());
  ClLentRecord *const reused = signals.take();
  bool                       was_older = false;
  for (ClLentRecord *registration : older) was_older = was_older || reused == registration;
  CHECK(was_older);
  CHECK_EQ(ClEventSignalsProbe::made(signals), 4u);
  CHECK_EQ(signals.outstanding(), 2u);
  newer->returned();
  reused->returned();
  CHECK_EQ(woken.count, 2u);
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, each_registration_is_counted_answered_once_whether_its_callback_or_the_shutdown_comes_first)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const first = signals.take();
  ClLentRecord *const second = signals.take();
  first->returned();
  CHECK_EQ(signals.outstanding(), 1u);
  signals.shut_down();
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(!second->retire());
  second->returned();
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK_EQ(woken.count, 1u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_registration_given_back_no_longer_signals)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const registration = signals.take();
  signals.give_back(registration);
  CHECK_EQ(signals.outstanding(), 0u);
  registration->returned();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, giving_back_what_was_never_taken_changes_nothing)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const registration = signals.take();
  signals.give_back(registration);
  signals.give_back(registration);
  signals.give_back(nullptr);
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_completion_with_no_device_bound_wakes_nobody)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  ClLentRecord *const registration = signals.take();
  CHECK(registration != nullptr);
  registration->returned();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.signalled(), 0u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_collection_that_cannot_grow_refuses_and_stays_usable)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *first = signals.take();
  CHECK(first != nullptr);
  platform.fail_allocation_at(1u);
  std::uint32_t taken = 1u;
  while (signals.take() != nullptr) taken++;
  CHECK_EQ(signals.outstanding(), taken);
  CHECK(signals.invariants_hold());
  signals.give_back(first);
  CHECK(signals.take() == first);
  CHECK(first->lent());
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, every_registration_of_a_full_collection_signals)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *taken[many] = {};
  for (uint32_t index = 0u; index < many; ++index) {
      taken[index] = signals.take();
  }
  for (uint32_t index = 0u; index < many; ++index) {
      taken[index]->returned();
  }
  CHECK_EQ(woken.count, many);
  CHECK_EQ(signals.signalled(), many);
  signals.shut_down();
  for (uint32_t index = 0u; index < many; ++index) {
      taken[index]->returned();
  }
  CHECK_EQ(woken.count, many);
  CHECK_EQ(signals.stale(), many);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_callback_naming_no_epoch_at_all_does_nothing)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  signals.signal_from_host(0u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.signalled(), 0u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, the_invariant_catches_a_count_that_disagrees_with_what_is_armed)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const taken = signals.take();
  CHECK(taken != nullptr);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::miscount(signals);
  CHECK(!signals.invariants_hold());
  signals.shut_down();
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, the_invariant_catches_a_registration_armed_for_another_session)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const taken = signals.take();
  CHECK(taken != nullptr);
  CHECK(signals.invariants_hold());
  av::ClLentRecordProbe::another_sessions_epoch(*taken);
  CHECK(!signals.invariants_hold());
  signals.shut_down();
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, the_invariant_catches_a_slot_disarmed_with_its_epoch_left_behind)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const taken = signals.take();
  CHECK(taken != nullptr);
  av::ClLentRecordProbe::given_back_by_the_host(*taken);
  CHECK(!signals.invariants_hold());
  signals.shut_down();
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, the_invariant_catches_an_epoch_of_nothing)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::an_epoch_of_nothing(signals);
  CHECK(!signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_callback_naming_another_sessions_epoch_wakes_nobody)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClLentRecord *const taken = signals.take();
  CHECK(taken != nullptr);
  signals.signal_from_host(ClEventSignalsProbe::epoch_of(signals) + 1u);
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.stale(), 1u);
  signals.signal_from_host(ClEventSignalsProbe::epoch_of(signals));
  CHECK_EQ(woken.count, 1u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK(signals.invariants_hold());
  signals.shut_down();
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_watched_event_wakes_the_device_once_it_reaches_what_was_asked_for)
{ forget_wakes();
  set_callback = SetCallback{};
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  CHECK_EQ(signals.watch(event_named(3), CL_COMPLETE), CL_SUCCESS);
  CHECK(set_callback.event == event_named(3));
  CHECK_EQ(set_callback.type, CL_COMPLETE);
  CHECK_EQ(signals.outstanding(), 1u);
  CHECK(signals.invariants_hold());
  set_callback.notify(set_callback.event, CL_COMPLETE, set_callback.user_data);
  CHECK_EQ(woken.count, 1u);
  CHECK(woken.context == &device);
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_watch_with_no_one_to_wake_or_one_the_driver_refuses_holds_no_registration)
{ forget_wakes();
  set_callback = SetCallback{};
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  CHECK_EQ(signals.watch(event_named(3), CL_COMPLETE), CL_INVALID_OPERATION);
  CHECK_EQ(set_callback.calls, 0);
  signals.bind(&wake, &device);
  set_callback.answer = CL_INVALID_EVENT;
  CHECK_EQ(signals.watch(event_named(3), CL_COMPLETE), CL_INVALID_EVENT);
  CHECK_EQ(set_callback.calls, 1);
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(!ClEventSignalsProbe::slot(signals, 0u).lent());
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

TEST(cl_event_signals, a_watch_with_no_room_for_a_registration_says_so_and_asks_the_driver_nothing)
{ forget_wakes();
  set_callback = SetCallback{};
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  platform.fail_allocation_at(1u);
  CHECK_EQ(signals.watch(event_named(3), CL_COMPLETE), CL_OUT_OF_HOST_MEMORY);
  CHECK_EQ(set_callback.calls, 0);
  CHECK_EQ(signals.outstanding(), 0u);
  platform.fail_allocation_at(0u);
  ClEventSignalsProbe::the_host_runs_every_callback(signals); }

namespace {

// A wake that holds the host's thread inside the signals until the test starts to end them, then long enough for an
// owner that does not wait for that thread to be gone, and notes whether it was.
struct HeldWake {
    bool inside = false;
    bool ending = false;
    bool ended = false;
    bool saw_end = false;
};

HeldWake held_wake;

void wake_held(void *)
{
    __atomic_store_n(&held_wake.inside, true, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&held_wake.ending, __ATOMIC_ACQUIRE)) sched_yield();
    const timespec outlast = {0, 100000000};
    nanosleep(&outlast, nullptr);
    __atomic_store_n(&held_wake.saw_end, __atomic_load_n(&held_wake.ended, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
}

void *reached_on_a_host_thread(void *)
{
    set_callback.notify(set_callback.event, CL_COMPLETE, set_callback.user_data);
    return nullptr;
}

}

TEST(cl_event_signals, signals_that_end_while_the_host_holds_a_registration_keep_it_and_its_late_callback_reaches_nothing_of_them)
{ forget_wakes();
  set_callback = SetCallback{};
  av::OutlivingBlocks blocks;
  {
      ClEventSignals signals(blocks);
      signals.bind(&wake, &device);
      CHECK_EQ(signals.watch(event_named(5), CL_COMPLETE), CL_SUCCESS);
      CHECK_EQ(signals.outstanding(), 1u);
  }
  CHECK(blocks.live() != 0u);
  set_callback.notify(set_callback.event, CL_COMPLETE, set_callback.user_data);
  CHECK_EQ(woken.count, 0u);
  CHECK(!static_cast<ClLentRecord *>(set_callback.user_data)->lent());
  CHECK_EQ(static_cast<ClLentRecord *>(set_callback.user_data)->late(), 1u); }

TEST(cl_event_signals, signals_that_end_while_a_callback_wakes_through_them_wait_for_it_to_leave)
{ forget_wakes();
  set_callback = SetCallback{};
  held_wake = HeldWake{};
  av::OutlivingBlocks                blocks;
  av::ObjectStorage<ClEventSignals> signals;
  CHECK(signals.construct(blocks) == av::Status::ok);
  signals.object().bind(&wake_held, &device);
  CHECK_EQ(signals.object().watch(event_named(6), CL_COMPLETE), CL_SUCCESS);
  pthread_t host = {};
  CHECK_EQ(pthread_create(&host, nullptr, &reached_on_a_host_thread, nullptr), 0);
  while (!__atomic_load_n(&held_wake.inside, __ATOMIC_ACQUIRE)) sched_yield();
  __atomic_store_n(&held_wake.ending, true, __ATOMIC_RELEASE);
  signals.destroy();
  __atomic_store_n(&held_wake.ended, true, __ATOMIC_RELEASE);
  CHECK_EQ(pthread_join(host, nullptr), 0);
  CHECK(!__atomic_load_n(&held_wake.saw_end, __ATOMIC_ACQUIRE));
  CHECK_EQ(blocks.live(), 0u); }

TEST(cl_event_signals, a_session_that_shuts_down_while_a_callback_wakes_through_it_waits_for_it_to_leave)
{ forget_wakes();
  set_callback = SetCallback{};
  held_wake = HeldWake{};
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake_held, &device);
  CHECK_EQ(signals.watch(event_named(7), CL_COMPLETE), CL_SUCCESS);
  pthread_t host = {};
  CHECK_EQ(pthread_create(&host, nullptr, &reached_on_a_host_thread, nullptr), 0);
  while (!__atomic_load_n(&held_wake.inside, __ATOMIC_ACQUIRE)) sched_yield();
  __atomic_store_n(&held_wake.ending, true, __ATOMIC_RELEASE);
  signals.shut_down();
  __atomic_store_n(&held_wake.ended, true, __ATOMIC_RELEASE);
  CHECK_EQ(pthread_join(host, nullptr), 0);
  CHECK(!__atomic_load_n(&held_wake.saw_end, __ATOMIC_ACQUIRE));
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(signals.invariants_hold()); }
