#include "executor/opencl/cl_user_events.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <CL/cl.h>
#include <cstdint>

using av::ClUserEvents;

namespace {

struct FakeEvent {
    cl_int status = CL_SUBMITTED;
    int    references = 1;
    bool   was_set = false;
    cl_int set_to = 0;
};

cl_int retain_answer = CL_SUCCESS;
cl_int info_answer = CL_SUCCESS;

cl_event as_event(FakeEvent &event) { return reinterpret_cast<cl_event>(&event); }

FakeEvent &fake(cl_event event) { return *reinterpret_cast<FakeEvent *>(event); }

void answer_everything()
{
    retain_answer = CL_SUCCESS;
    info_answer = CL_SUCCESS;
}

}

extern "C" cl_int clRetainEvent(cl_event event)
{
    if (retain_answer != CL_SUCCESS) return retain_answer;
    fake(event).references++;
    return CL_SUCCESS;
}

extern "C" cl_int clReleaseEvent(cl_event event)
{
    fake(event).references--;
    return CL_SUCCESS;
}

extern "C" cl_int clGetEventInfo(cl_event event, cl_event_info what, size_t, void *value, size_t *)
{
    if (info_answer != CL_SUCCESS || what != CL_EVENT_COMMAND_EXECUTION_STATUS) return CL_INVALID_EVENT;
    *static_cast<cl_int *>(value) = fake(event).status;
    return CL_SUCCESS;
}

extern "C" cl_int clSetUserEventStatus(cl_event event, cl_int status)
{
    fake(event).was_set = true;
    fake(event).set_to = status;
    fake(event).status = status;
    return CL_SUCCESS;
}

TEST(cl_user_events, fail_pending_fails_only_the_events_the_guest_never_set_and_lets_go_of_every_one)
{ answer_everything();
  av::MockPlatform platform;
  FakeEvent waiting;
  FakeEvent finished;
  finished.status = CL_COMPLETE;
  FakeEvent failed;
  failed.status = -5;
  {
      ClUserEvents events(platform);
      events.track(as_event(waiting));
      events.track(as_event(finished));
      events.track(as_event(failed));
      CHECK_EQ(waiting.references, 2);
      CHECK_EQ(events.fail_pending(), 1u);
      CHECK(waiting.was_set);
      CHECK_EQ(waiting.set_to, CL_INVALID_OPERATION);
      CHECK(!finished.was_set);
      CHECK(!failed.was_set);
      CHECK_EQ(waiting.references, 1);
      CHECK_EQ(finished.references, 1);
      CHECK_EQ(failed.references, 1);
      CHECK_EQ(events.fail_pending(), 0u);
  }
  CHECK_EQ(waiting.references, 1); }

TEST(cl_user_events, an_event_the_guest_settled_is_let_go_at_once_and_never_failed)
{ answer_everything();
  av::MockPlatform platform;
  ClUserEvents events(platform);
  FakeEvent settled;
  events.track(as_event(settled));
  events.settled(as_event(settled));
  CHECK_EQ(settled.references, 1);
  events.settled(as_event(settled));
  CHECK_EQ(settled.references, 1);
  CHECK_EQ(events.fail_pending(), 0u);
  CHECK(!settled.was_set); }

TEST(cl_user_events, an_event_tracked_twice_is_held_once_and_no_event_is_held_at_all)
{ answer_everything();
  av::MockPlatform platform;
  ClUserEvents events(platform);
  FakeEvent twice;
  events.track(as_event(twice));
  events.track(as_event(twice));
  events.track(nullptr);
  CHECK_EQ(twice.references, 2);
  CHECK_EQ(events.fail_pending(), 1u);
  CHECK_EQ(twice.references, 1); }

TEST(cl_user_events, an_event_it_cannot_retain_or_remember_is_not_tracked_and_keeps_its_count)
{ answer_everything();
  av::MockPlatform platform;
  ClUserEvents events(platform);
  FakeEvent refused;
  retain_answer = CL_INVALID_EVENT;
  events.track(as_event(refused));
  retain_answer = CL_SUCCESS;
  CHECK_EQ(refused.references, 1);
  FakeEvent unstored;
  platform.fail_allocation_at(1u);
  events.track(as_event(unstored));
  CHECK_EQ(unstored.references, 1);
  CHECK_EQ(events.fail_pending(), 0u);
  CHECK(!refused.was_set);
  CHECK(!unstored.was_set); }

TEST(cl_user_events, an_event_whose_status_cannot_be_read_is_let_go_without_being_failed)
{ answer_everything();
  av::MockPlatform platform;
  ClUserEvents events(platform);
  FakeEvent unreadable;
  events.track(as_event(unreadable));
  info_answer = CL_INVALID_EVENT;
  CHECK_EQ(events.fail_pending(), 0u);
  info_answer = CL_SUCCESS;
  CHECK(!unreadable.was_set);
  CHECK_EQ(unreadable.references, 1); }

TEST(cl_user_events, destroying_the_collection_fails_and_lets_go_of_what_is_still_pending)
{ answer_everything();
  av::MockPlatform platform;
  FakeEvent pending;
  {
      ClUserEvents events(platform);
      events.track(as_event(pending));
  }
  CHECK(pending.was_set);
  CHECK_EQ(pending.set_to, CL_INVALID_OPERATION);
  CHECK_EQ(pending.references, 1); }

TEST(cl_user_events, pending_holds_while_an_event_the_guest_made_is_unset_and_ends_when_it_is_set_or_failed)
{ answer_everything();
  av::MockPlatform platform;
  ClUserEvents events(platform);
  CHECK(!events.pending());
  FakeEvent set_later;
  events.track(as_event(set_later));
  CHECK(events.pending());
  events.settled(as_event(set_later));
  CHECK(!events.pending());
  FakeEvent abandoned;
  events.track(as_event(abandoned));
  CHECK(events.pending());
  CHECK_EQ(events.fail_pending(), 1u);
  CHECK(!events.pending()); }
