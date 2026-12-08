#include "executor/opencl/cl_event_registration.hpp"
#include "executor/opencl/cl_event_signals.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <CL/cl.h>

#include <cstdint>

using av::ClEventRegistration;
using av::ClEventRegistrationProbe;
using av::ClEventSignals;
using av::ClEventSignalsProbe;

namespace av {
struct ClEventRegistrationProbe {
    static void an_epoch_with_no_owner(ClEventRegistration &slot)
    { slot.owner_ = nullptr; slot.generation_ = 1u; }
    static void lent_with_no_owner(ClEventRegistration &slot)
    { slot.owner_ = nullptr; slot.lent_ = true; }
    static void an_epoch_it_is_not_lent_for(ClEventRegistration &slot)
    { slot.lent_ = false; slot.generation_ = 1u; }
    static void another_sessions_epoch(ClEventRegistration &slot) { slot.generation_ += 1u; }
    static void given_back_by_the_host(ClEventRegistration &slot) { slot.lent_ = false; }
};

struct ClEventSignalsProbe {
    static ClEventRegistration &slot(ClEventSignals &signals, std::uint32_t index)
    { return *signals.slots_.at(index); }
    static std::uint32_t made(const ClEventSignals &signals) { return signals.slots_.slots(); }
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
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, a_registration_that_completes_wakes_the_device_once)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  CHECK(signals.bound());
  ClEventRegistration *const registration = signals.take();
  CHECK(registration != nullptr);
  CHECK_EQ(signals.outstanding(), 1u);
  CHECK(signals.invariants_hold());
  registration->completed();
  CHECK_EQ(woken.count, 1u);
  CHECK(woken.context == &device);
  CHECK_EQ(signals.signalled(), 1u);
  CHECK_EQ(signals.stale(), 0u);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, a_completed_registration_gives_its_slot_back)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *held[many] = {};
  for (ClEventRegistration *&registration : held) registration = signals.take();
  CHECK(held[many - 1u] != nullptr);
  CHECK_EQ(signals.outstanding(), many);
  CHECK(signals.invariants_hold());
  for (ClEventRegistration *registration : held) registration->completed();
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK_EQ(signals.signalled(), many);
  CHECK(!held[0]->lent());
  CHECK(signals.invariants_hold());
  held[0]->completed();
  CHECK_EQ(signals.stale(), 1u);
  CHECK_EQ(signals.outstanding(), 0u);
  for (ClEventRegistration *&registration : held) registration = signals.take();
  CHECK(held[many - 1u] != nullptr);
  CHECK_EQ(signals.outstanding(), many);
  CHECK_EQ(ClEventSignalsProbe::made(signals), many);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, the_device_bound_last_is_the_one_woken)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const registration = signals.take();
  signals.bind(&wake_other, &another_device);
  registration->completed();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(other.count, 1u);
  CHECK(other.context == &another_device);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, a_callback_after_shutting_down_does_nothing_at_all)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const registration = signals.take();
  signals.shut_down();
  CHECK(!signals.bound());
  CHECK_EQ(signals.outstanding(), 0u);
  registration->completed();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.signalled(), 0u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, a_callback_from_a_session_before_this_one_does_nothing)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const older = signals.take();
  signals.shut_down();
  CHECK(older->lent());
  CHECK(signals.invariants_hold());
  signals.bind(&wake, &device);
  ClEventRegistration *const newer = signals.take();
  CHECK(older != newer);
  CHECK_EQ(signals.outstanding(), 1u);
  older->completed();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK_EQ(signals.outstanding(), 1u);
  CHECK(newer->lent());
  CHECK(signals.invariants_hold());
  newer->completed();
  CHECK_EQ(woken.count, 1u);
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, a_slot_the_host_still_holds_is_taken_again_only_once_its_callback_has_run)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *older[3] = {};
  for (ClEventRegistration *&registration : older) registration = signals.take();
  signals.shut_down();
  CHECK_EQ(signals.outstanding(), 0u);
  signals.bind(&wake, &device);
  ClEventRegistration *const newer = signals.take();
  for (ClEventRegistration *registration : older) CHECK(newer != registration);
  CHECK_EQ(ClEventSignalsProbe::made(signals), 4u);
  for (ClEventRegistration *registration : older) registration->completed();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.stale(), 3u);
  CHECK_EQ(signals.outstanding(), 1u);
  CHECK(signals.invariants_hold());
  ClEventRegistration *const reused = signals.take();
  bool                       was_older = false;
  for (ClEventRegistration *registration : older) was_older = was_older || reused == registration;
  CHECK(was_older);
  CHECK_EQ(ClEventSignalsProbe::made(signals), 4u);
  CHECK_EQ(signals.outstanding(), 2u);
  newer->completed();
  reused->completed();
  CHECK_EQ(woken.count, 2u);
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, each_registration_is_counted_answered_once_whether_its_callback_or_the_shutdown_comes_first)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const first = signals.take();
  ClEventRegistration *const second = signals.take();
  first->completed();
  CHECK_EQ(signals.outstanding(), 1u);
  signals.shut_down();
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(!second->retire());
  second->completed();
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK_EQ(woken.count, 1u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, a_registration_given_back_no_longer_signals)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const registration = signals.take();
  signals.give_back(registration);
  CHECK_EQ(signals.outstanding(), 0u);
  registration->completed();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, giving_back_what_was_never_taken_changes_nothing)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const registration = signals.take();
  signals.give_back(registration);
  signals.give_back(registration);
  signals.give_back(nullptr);
  CHECK_EQ(signals.outstanding(), 0u);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, a_completion_with_no_device_bound_wakes_nobody)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  ClEventRegistration *const registration = signals.take();
  CHECK(registration != nullptr);
  registration->completed();
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.signalled(), 0u);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, a_collection_that_cannot_grow_refuses_and_stays_usable)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *first = signals.take();
  CHECK(first != nullptr);
  platform.fail_allocation_at(1u);
  std::uint32_t taken = 1u;
  while (signals.take() != nullptr) taken++;
  CHECK_EQ(signals.outstanding(), taken);
  CHECK(signals.invariants_hold());
  signals.give_back(first);
  CHECK(signals.take() == first);
  CHECK(first->lent());
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, every_registration_of_a_full_collection_signals)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *taken[many] = {};
  for (uint32_t index = 0u; index < many; ++index) {
      taken[index] = signals.take();
  }
  for (uint32_t index = 0u; index < many; ++index) {
      taken[index]->completed();
  }
  CHECK_EQ(woken.count, many);
  CHECK_EQ(signals.signalled(), many);
  signals.shut_down();
  for (uint32_t index = 0u; index < many; ++index) {
      taken[index]->completed();
  }
  CHECK_EQ(woken.count, many);
  CHECK_EQ(signals.stale(), many);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_registration, one_that_belongs_to_nothing_signals_nothing)
{ ClEventRegistration registration;
  CHECK(!registration.lent());
  CHECK_EQ(registration.generation(), 0u);
  CHECK(registration.invariants_hold());
  registration.completed();
  CHECK(registration.invariants_hold()); }

TEST(cl_event_registration, arming_carries_the_generation_it_was_armed_at)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  ClEventRegistration registration;
  registration.bind(signals);
  registration.arm(7u);
  CHECK(registration.lent());
  CHECK_EQ(registration.generation(), 7u);
  CHECK(registration.invariants_hold());
  CHECK(registration.retire());
  CHECK(registration.lent());
  CHECK_EQ(registration.generation(), 0u);
  CHECK(registration.invariants_hold());
  CHECK(!registration.disarm());
  CHECK(!registration.lent());
  CHECK(registration.invariants_hold());
  registration.arm(8u);
  CHECK(registration.disarm());
  CHECK(!registration.lent());
  CHECK_EQ(registration.generation(), 0u); }

TEST(cl_event_signals, a_callback_naming_no_epoch_at_all_does_nothing)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  signals.signal_from_host(0u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.signalled(), 0u);
  CHECK(signals.invariants_hold()); }

TEST(cl_event_signals, the_invariant_catches_a_count_that_disagrees_with_what_is_armed)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const taken = signals.take();
  CHECK(taken != nullptr);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::miscount(signals);
  CHECK(!signals.invariants_hold());
  signals.shut_down(); }

TEST(cl_event_signals, the_invariant_catches_a_registration_armed_for_another_session)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const taken = signals.take();
  CHECK(taken != nullptr);
  CHECK(signals.invariants_hold());
  ClEventRegistrationProbe::another_sessions_epoch(*taken);
  CHECK(!signals.invariants_hold());
  signals.shut_down(); }

TEST(cl_event_signals, the_invariant_catches_a_slot_disarmed_with_its_epoch_left_behind)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const taken = signals.take();
  CHECK(taken != nullptr);
  ClEventRegistrationProbe::given_back_by_the_host(*taken);
  CHECK(!signals.invariants_hold());
  signals.shut_down(); }

TEST(cl_event_signals, the_invariant_catches_an_epoch_of_nothing)
{ av::MockPlatform platform;
  ClEventSignals   signals(platform);
  CHECK(signals.invariants_hold());
  ClEventSignalsProbe::an_epoch_of_nothing(signals);
  CHECK(!signals.invariants_hold()); }

TEST(cl_event_signals, a_registrations_invariant_catches_an_owner_and_an_epoch_disagreeing)
{ ClEventRegistration idle;
  CHECK(idle.invariants_hold());
  ClEventRegistrationProbe::an_epoch_with_no_owner(idle);
  CHECK(!idle.invariants_hold());

  ClEventRegistration armed;
  ClEventRegistrationProbe::lent_with_no_owner(armed);
  CHECK(!armed.invariants_hold());

  av::MockPlatform           platform;
  ClEventSignals             signals(platform);
  ClEventRegistration *const taken = signals.take();
  CHECK(taken != nullptr);
  ClEventRegistrationProbe::an_epoch_it_is_not_lent_for(*taken);
  CHECK(!taken->invariants_hold());
  signals.shut_down(); }

TEST(cl_event_signals, a_callback_naming_another_sessions_epoch_wakes_nobody)
{ forget_wakes();
  av::MockPlatform platform;
  ClEventSignals   signals(platform);
  signals.bind(&wake, &device);
  ClEventRegistration *const taken = signals.take();
  CHECK(taken != nullptr);
  signals.signal_from_host(ClEventSignalsProbe::epoch_of(signals) + 1u);
  CHECK_EQ(woken.count, 0u);
  CHECK_EQ(signals.stale(), 1u);
  signals.signal_from_host(ClEventSignalsProbe::epoch_of(signals));
  CHECK_EQ(woken.count, 1u);
  CHECK_EQ(signals.stale(), 1u);
  CHECK(signals.invariants_hold());
  signals.shut_down(); }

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
  CHECK(signals.invariants_hold()); }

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
  CHECK(signals.invariants_hold()); }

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
  platform.fail_allocation_at(0u); }
