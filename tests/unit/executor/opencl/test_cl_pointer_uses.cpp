#include "core/platform/poll_clock.hpp"
#include "executor/opencl/cl_event_signals.hpp"
#include "executor/opencl/cl_pointer_uses.hpp"
#include "executor/teardown_budget.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <CL/cl.h>

#include <cstdint>

using av::ClEventSignals;
using av::ClPointerUses;
using av::Status;

namespace av {
struct ClPointerUsesProbe {
    static ClPointerUses::Tally &tally(ClPointerUses &uses, std::uint64_t memory) { return *uses.tallies_.find(memory); }
    static void overcounted(ClPointerUses &uses, std::uint64_t memory) { tally(uses, memory).uses_++; }
    static void undercounted(ClPointerUses &uses, std::uint64_t memory) { tally(uses, memory).uses_--; }
    static void newest_past_the_end(ClPointerUses &uses, std::uint64_t memory) { tally(uses, memory).newest_ = uses.uses_.size(); }
    static void newest_of_another(ClPointerUses &uses, std::uint64_t memory, std::uint32_t index) { tally(uses, memory).newest_ = index; }
    static void an_empty_tally(ClPointerUses &uses, std::uint64_t memory)
    { std::uint32_t slot = 0u;
      CHECK_STATUS(uses.tallies_.insert(memory, ClPointerUses::Tally{0u, ClPointerUses::no_use, false}, slot), Status::ok); }
    static void an_untallied_use(ClPointerUses &uses, std::uint64_t memory)
    { CHECK_STATUS(uses.uses_.append(ClPointerUses::Use{memory, nullptr, nullptr, ClPointerUses::no_use, ClPointerUses::Wake::none}),
                   Status::ok); }
    static void nothing_staged(ClPointerUses &uses) { uses.staged_ = 0u; }
    static void staged_past_the_end(ClPointerUses &uses) { uses.staged_ = uses.uses_.size() + 1u; }
    static void a_use_of_no_memory(ClPointerUses &uses) { uses.uses_.at(0u).memory_ = 0u; }
    static void a_poll_too_many(ClPointerUses &uses) { uses.unsignalled_++; }
    static void a_staged_use_watched(ClPointerUses &uses)
    { CHECK(uses.stage(0x7F00'0002'0000ull, nullptr));
      uses.uses_.at(uses.uses_.size() - 1u).wake_ = ClPointerUses::Wake::signals; }
};
}

namespace {

constexpr std::uint32_t fake_count = 8u;
constexpr std::uint32_t most_callbacks = 8u;

struct FakeEvent {
    cl_int status = CL_QUEUED;
    int    references = 1;
    int    queries = 0;
    bool   unreadable = false;
};

struct Callback {
    cl_event event = nullptr;
    void(CL_CALLBACK *notify)(cl_event, cl_int, void *) = nullptr;
    void *user_data = nullptr;
};

int queue_of_every_command = 0;

struct Driver {
    FakeEvent        events[fake_count];
    int              buffers[fake_count] = {};
    cl_int           event_retain = CL_SUCCESS;
    cl_int           buffer_retain = CL_SUCCESS;
    Callback         callbacks[most_callbacks];
    std::uint32_t    watched = 0u;
    cl_int           callback_answer = CL_SUCCESS;
    cl_command_queue queue = reinterpret_cast<cl_command_queue>(&queue_of_every_command);
    cl_int           queue_answer = CL_SUCCESS;
    int              flushes = 0;
    cl_command_queue flushed = nullptr;
};

Driver        driver;
std::uint32_t woken = 0u;

void wake(void *) { woken++; }

void fire(std::uint32_t callback)
{
    driver.callbacks[callback].notify(driver.callbacks[callback].event, CL_COMPLETE, driver.callbacks[callback].user_data);
    driver.callbacks[callback].notify = nullptr;
}

// A driver runs every callback it was handed once its event completes; one the test never fired runs as the test ends.
void fire_what_is_left()
{
    for (std::uint32_t callback = 0u; callback < most_callbacks; callback++)
        if (driver.callbacks[callback].notify != nullptr) fire(callback);
}

cl_event  event(std::uint32_t index) { return reinterpret_cast<cl_event>(&driver.events[index]); }
FakeEvent &fake(cl_event named) { return *reinterpret_cast<FakeEvent *>(named); }
cl_mem    buffer(std::uint32_t index) { return reinterpret_cast<cl_mem>(&driver.buffers[index]); }
int       held(std::uint32_t index) { return driver.buffers[index]; }

constexpr std::uint64_t block_a = 0x7F00'0000'1000ull;
constexpr std::uint64_t block_b = 0x7F00'0000'8000ull;

class StepClock final : public av::PollClock {
public:
    std::uint64_t now_nanoseconds() const override { return now_; }
    void          pause(std::uint64_t nanoseconds) override { now_ += nanoseconds; pauses_++; }
    std::uint64_t now_ = 1u;
    int           pauses_ = 0;
};

struct Rig {
    Rig() : blocks(), signals(blocks), uses(blocks, signals)
    { driver = Driver{};
      woken = 0u;
      signals.bind(&wake, nullptr); }
    ~Rig() { fire_what_is_left(); }
    Rig(const Rig &) = delete;
    Rig &operator=(const Rig &) = delete;
    void used(std::uint64_t memory, std::uint32_t command)
    { CHECK(uses.stage(memory, nullptr));
      uses.commit(event(command)); }

    av::FailingBlocks blocks;
    ClEventSignals    signals;
    ClPointerUses     uses;
};

}

extern "C" {

CL_API_ENTRY cl_int CL_API_CALL clGetEventInfo(cl_event named, cl_event_info asked, size_t, void *value, size_t *)
{ if (asked == CL_EVENT_COMMAND_QUEUE) {
      *static_cast<cl_command_queue *>(value) = driver.queue;
      return driver.queue_answer;
  }
  fake(named).queries++;
  if (fake(named).unreadable) return CL_INVALID_EVENT;
  *static_cast<cl_int *>(value) = fake(named).status;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clSetEventCallback(cl_event named, cl_int, void(CL_CALLBACK *notify)(cl_event, cl_int, void *),
                                                   void *user_data)
{ if (driver.callback_answer != CL_SUCCESS) return driver.callback_answer;
  driver.callbacks[driver.watched++ % most_callbacks] = Callback{named, notify, user_data};
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clFlush(cl_command_queue queue)
{ driver.flushes++;
  driver.flushed = queue;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clRetainEvent(cl_event named)
{ if (driver.event_retain != CL_SUCCESS) return driver.event_retain;
  fake(named).references++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseEvent(cl_event named)
{ fake(named).references--;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clRetainMemObject(cl_mem memobj)
{ if (driver.buffer_retain != CL_SUCCESS) return driver.buffer_retain;
  (*reinterpret_cast<int *>(memobj))++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseMemObject(cl_mem memobj)
{ (*reinterpret_cast<int *>(memobj))--;
  return CL_SUCCESS; }

}

TEST(cl_pointer_uses, a_use_holds_the_event_of_its_command_until_settle_sees_it_run)
{ Rig rig;
  CHECK(rig.uses.stage(block_a, nullptr));
  CHECK(rig.uses.staged());
  CHECK(rig.uses.in_use(block_a));
  rig.uses.commit(event(0));
  CHECK(!rig.uses.staged());
  CHECK_EQ(fake(event(0)).references, 2);
  CHECK(rig.uses.invariants_hold());
  rig.uses.settle();
  CHECK(rig.uses.in_use(block_a));
  CHECK(!rig.uses.in_use(block_b));
  fake(event(0)).status = CL_RUNNING;
  rig.uses.settle();
  CHECK(rig.uses.in_use(block_a));
  fake(event(0)).status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(!rig.uses.in_use(block_a));
  CHECK_EQ(rig.uses.count(), 0u);
  CHECK_EQ(fake(event(0)).references, 1);
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, a_command_that_ended_in_an_error_has_run_as_far_as_it_will)
{ Rig rig;
  rig.used(block_a, 0u);
  fake(event(0)).status = CL_OUT_OF_RESOURCES;
  rig.uses.settle();
  CHECK(!rig.uses.in_use(block_a)); }

TEST(cl_pointer_uses, an_event_the_driver_cannot_read_is_never_taken_to_have_run)
{ Rig rig;
  rig.used(block_a, 0u);
  fake(event(0)).status = CL_COMPLETE;
  fake(event(0)).unreadable = true;
  rig.uses.settle();
  CHECK(rig.uses.in_use(block_a));
  fake(event(0)).unreadable = false;
  rig.uses.settle();
  CHECK(!rig.uses.in_use(block_a)); }

TEST(cl_pointer_uses, the_uses_of_one_command_ask_the_driver_once_and_each_hold_the_event)
{ Rig rig;
  CHECK(rig.uses.stage(block_a, nullptr));
  CHECK(rig.uses.stage(block_b, nullptr));
  rig.uses.commit(event(0));
  CHECK_EQ(fake(event(0)).references, 3);
  rig.used(block_a, 1u);
  rig.uses.settle();
  CHECK_EQ(fake(event(0)).queries, 1);
  CHECK_EQ(fake(event(1)).queries, 1);
  fake(event(0)).status = CL_COMPLETE;
  rig.uses.settle();
  CHECK_EQ(fake(event(0)).queries, 2);
  CHECK_EQ(fake(event(0)).references, 1);
  CHECK(rig.uses.in_use(block_a));
  CHECK(!rig.uses.in_use(block_b));
  CHECK_EQ(rig.uses.count(), 1u); }

TEST(cl_pointer_uses, a_use_whose_event_could_not_be_held_keeps_its_memory_for_good)
{ Rig rig;
  driver.event_retain = CL_OUT_OF_HOST_MEMORY;
  rig.used(block_a, 0u);
  CHECK_EQ(fake(event(0)).references, 1);
  fake(event(0)).status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(rig.uses.in_use(block_a));
  CHECK_EQ(fake(event(0)).queries, 0);
  CHECK(rig.uses.stage(block_b, nullptr));
  rig.uses.commit(nullptr);
  rig.uses.settle();
  CHECK(rig.uses.in_use(block_b));
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, a_use_of_a_mapping_holds_its_buffer_until_its_command_has_run)
{ Rig rig;
  CHECK(rig.uses.stage(block_a, buffer(0)));
  CHECK_EQ(held(0), 1);
  rig.uses.commit(event(0));
  rig.uses.settle();
  CHECK_EQ(held(0), 1);
  fake(event(0)).status = CL_COMPLETE;
  rig.uses.settle();
  CHECK_EQ(held(0), 0); }

TEST(cl_pointer_uses, an_abandoned_command_leaves_no_use_and_gives_back_what_it_held)
{ Rig rig;
  rig.used(block_a, 0u);
  CHECK(rig.uses.stage(block_b, buffer(1)));
  CHECK(rig.uses.stage(block_a, nullptr));
  rig.uses.abandon();
  CHECK(!rig.uses.staged());
  CHECK(!rig.uses.in_use(block_b));
  CHECK_EQ(held(1), 0);
  CHECK_EQ(rig.uses.count(), 1u);
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, a_buffer_that_cannot_be_held_or_a_use_with_no_room_is_refused_and_holds_nothing)
{ Rig rig;
  driver.buffer_retain = CL_INVALID_MEM_OBJECT;
  CHECK(!rig.uses.stage(block_a, buffer(0)));
  CHECK_EQ(rig.uses.count(), 0u);
  driver.buffer_retain = CL_SUCCESS;
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK(!rig.uses.stage(block_a, buffer(0)));
  CHECK_EQ(held(0), 0);
  CHECK_EQ(rig.uses.count(), 0u);
  CHECK(!rig.uses.staged()); }

TEST(cl_pointer_uses, no_memory_is_no_use)
{ Rig rig;
  CHECK(rig.uses.stage(0u, nullptr));
  CHECK(!rig.uses.staged());
  CHECK(!rig.uses.in_use(0u)); }

TEST(cl_pointer_uses, a_settle_while_a_command_is_staged_keeps_it_staged_behind_what_it_kept)
{ Rig rig;
  rig.used(block_a, 0u);
  rig.used(block_b, 1u);
  CHECK(rig.uses.stage(block_a, nullptr));
  fake(event(0)).status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(rig.uses.staged());
  CHECK_EQ(rig.uses.count(), 2u);
  CHECK(rig.uses.invariants_hold());
  rig.uses.commit(event(2));
  CHECK(!rig.uses.staged());
  CHECK_EQ(fake(event(2)).references, 2);
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, behind_adds_the_event_of_every_use_still_to_run_after_the_guest_s_own)
{ Rig rig;
  rig.used(block_a, 0u);
  rig.used(block_b, 1u);
  rig.used(block_a, 2u);
  const cl_event listed[1] = {event(5)};
  cl_uint         count = 0u;
  const cl_event *joined = nullptr;
  CHECK_STATUS(rig.uses.behind(block_a, 1u, listed, count, joined), Status::ok);
  CHECK_EQ(count, 3u);
  CHECK(joined[0] == event(5));
  CHECK(joined[1] == event(0));
  CHECK(joined[2] == event(2));
  CHECK_STATUS(rig.uses.behind(block_b, 0u, nullptr, count, joined), Status::ok);
  CHECK_EQ(count, 1u);
  CHECK(joined[0] == event(1)); }

TEST(cl_pointer_uses, behind_hands_the_guest_s_list_on_when_nothing_uses_the_memory)
{ Rig rig;
  rig.used(block_a, 0u);
  const cl_event listed[1] = {event(5)};
  cl_uint         count = 0u;
  const cl_event *joined = nullptr;
  CHECK_STATUS(rig.uses.behind(block_b, 1u, listed, count, joined), Status::ok);
  CHECK_EQ(count, 1u);
  CHECK(joined == listed);
  CHECK_STATUS(rig.uses.behind(block_b, 0u, nullptr, count, joined), Status::ok);
  CHECK_EQ(count, 0u);
  CHECK(joined == nullptr); }

TEST(cl_pointer_uses, behind_refuses_while_a_use_has_no_event_to_wait_for)
{ Rig rig;
  driver.event_retain = CL_OUT_OF_HOST_MEMORY;
  rig.used(block_a, 0u);
  driver.event_retain = CL_SUCCESS;
  cl_uint         count = 0u;
  const cl_event *joined = nullptr;
  CHECK_STATUS(rig.uses.behind(block_a, 0u, nullptr, count, joined), Status::invalid_state); }

TEST(cl_pointer_uses, behind_with_no_room_for_the_joined_list_or_a_list_too_long_to_join_says_so)
{ Rig rig;
  rig.used(block_a, 0u);
  cl_uint         count = 0u;
  const cl_event *joined = nullptr;
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK_STATUS(rig.uses.behind(block_a, 0u, nullptr, count, joined), Status::no_memory);
  rig.blocks.heal();
  const cl_event listed[1] = {event(5)};
  CHECK_STATUS(rig.uses.behind(block_a, ~cl_uint{0}, listed, count, joined), Status::no_memory); }

TEST(cl_pointer_uses, drain_waits_for_every_use_and_gives_up_at_the_budget)
{ Rig rig;
  StepClock clock;
  rig.used(block_a, 0u);
  av::TeardownBudget spent(clock, 1000000u);
  CHECK(!rig.uses.drain(clock, spent));
  CHECK(clock.pauses_ > 0);
  CHECK(rig.uses.in_use(block_a));
  fake(event(0)).status = CL_COMPLETE;
  av::TeardownBudget none(clock, 0u);
  CHECK(rig.uses.drain(clock, none));
  CHECK_EQ(rig.uses.count(), 0u); }

TEST(cl_pointer_uses, release_all_lets_go_of_every_event_and_buffer_it_held)
{ Rig rig;
  rig.used(block_a, 0u);
  CHECK(rig.uses.stage(block_b, buffer(0)));
  rig.uses.commit(event(1));
  CHECK(rig.uses.stage(block_b, buffer(1)));
  rig.uses.release_all();
  CHECK_EQ(rig.uses.count(), 0u);
  CHECK(!rig.uses.staged());
  CHECK_EQ(fake(event(0)).references, 1);
  CHECK_EQ(fake(event(1)).references, 1);
  CHECK_EQ(held(0), 0);
  CHECK_EQ(held(1), 0);
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, the_destructor_lets_go_of_what_is_left)
{ driver = Driver{};
  { av::FailingBlocks blocks;
    ClEventSignals    signals(blocks);
    ClPointerUses     uses(blocks, signals);
    CHECK(uses.stage(block_a, buffer(0)));
    uses.commit(event(0));
    CHECK_EQ(driver.events[0].references, 2); }
  CHECK_EQ(driver.events[0].references, 1);
  CHECK_EQ(held(0), 0); }

TEST(cl_pointer_uses, memory_reached_by_an_out_of_order_queue_is_in_use_until_its_last_command_has_run_in_any_order)
{ Rig rig;
  rig.used(block_a, 0u);
  rig.used(block_b, 1u);
  rig.used(block_a, 2u);
  rig.used(block_a, 3u);
  fake(event(2)).status = CL_COMPLETE;
  fake(event(1)).status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(rig.uses.in_use(block_a));
  CHECK(!rig.uses.in_use(block_b));
  CHECK_EQ(rig.uses.count(), 2u);
  CHECK(rig.uses.invariants_hold());
  cl_uint         count = 0u;
  const cl_event *joined = nullptr;
  CHECK_STATUS(rig.uses.behind(block_a, 0u, nullptr, count, joined), Status::ok);
  CHECK_EQ(count, 2u);
  CHECK(joined[0] == event(0));
  CHECK(joined[1] == event(3));
  rig.used(block_b, 4u);
  fake(event(3)).status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(rig.uses.in_use(block_a));
  CHECK_STATUS(rig.uses.behind(block_a, 0u, nullptr, count, joined), Status::ok);
  CHECK_EQ(count, 1u);
  CHECK(joined[0] == event(0));
  fake(event(0)).status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(!rig.uses.in_use(block_a));
  CHECK(rig.uses.in_use(block_b));
  CHECK_EQ(fake(event(0)).references, 1);
  CHECK_EQ(fake(event(2)).references, 1);
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, an_abandoned_command_leaves_each_memory_waiting_for_exactly_what_it_did_before)
{ Rig rig;
  rig.used(block_a, 0u);
  CHECK(rig.uses.stage(block_a, nullptr));
  CHECK(rig.uses.stage(block_b, nullptr));
  CHECK(rig.uses.stage(block_a, nullptr));
  CHECK(rig.uses.invariants_hold());
  rig.uses.abandon();
  CHECK(rig.uses.invariants_hold());
  cl_uint         count = 0u;
  const cl_event *joined = nullptr;
  CHECK_STATUS(rig.uses.behind(block_a, 0u, nullptr, count, joined), Status::ok);
  CHECK_EQ(count, 1u);
  CHECK(joined[0] == event(0));
  rig.used(block_b, 1u);
  CHECK_STATUS(rig.uses.behind(block_b, 0u, nullptr, count, joined), Status::ok);
  CHECK_EQ(count, 1u);
  CHECK(joined[0] == event(1)); }

TEST(cl_pointer_uses, a_use_with_no_room_to_grow_into_leaves_its_memory_as_it_was)
{ Rig rig;
  rig.used(block_a, 0u);
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  std::uint32_t kept = 1u;
  while (rig.uses.stage(block_a, nullptr)) kept++;
  CHECK_EQ(rig.uses.count(), kept);
  CHECK(rig.uses.invariants_hold());
  CHECK(!rig.uses.stage(block_b, buffer(0)));
  CHECK(!rig.uses.in_use(block_b));
  CHECK_EQ(held(0), 0);
  CHECK_EQ(rig.uses.count(), kept);
  CHECK(rig.uses.invariants_hold());
  rig.uses.abandon();
  CHECK_EQ(rig.uses.count(), 1u);
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, the_invariant_catches_a_tally_that_is_not_the_uses_of_its_memory)
{ const auto broken = [](void (*corrupt)(ClPointerUses &)) {
      Rig rig;
      rig.used(block_a, 0u);
      rig.used(block_b, 1u);
      rig.used(block_a, 2u);
      CHECK(rig.uses.invariants_hold());
      corrupt(rig.uses);
      const bool holds = rig.uses.invariants_hold();
      rig.uses.release_all();
      return holds;
  };
  using Probe = av::ClPointerUsesProbe;
  CHECK(!broken([](ClPointerUses &uses) { Probe::overcounted(uses, block_a); }));
  CHECK(!broken([](ClPointerUses &uses) { Probe::undercounted(uses, block_a); }));
  CHECK(!broken([](ClPointerUses &uses) { Probe::newest_past_the_end(uses, block_a); }));
  CHECK(!broken([](ClPointerUses &uses) { Probe::newest_of_another(uses, block_a, 1u); }));
  CHECK(!broken([](ClPointerUses &uses) { Probe::an_empty_tally(uses, 0x7F00'0001'0000ull); }));
  CHECK(!broken([](ClPointerUses &uses) { Probe::an_untallied_use(uses, block_b); }));
  CHECK(!broken(Probe::nothing_staged));
  CHECK(!broken(Probe::staged_past_the_end));
  CHECK(!broken(Probe::a_use_of_no_memory));
  CHECK(!broken(Probe::a_poll_too_many));
  CHECK(!broken(Probe::a_staged_use_watched)); }

TEST(cl_pointer_uses, a_command_holding_a_buffer_signals_the_session_once_it_has_run_and_is_never_polled_for)
{ Rig rig;
  CHECK(rig.uses.stage(block_a, buffer(0)));
  CHECK(rig.uses.stage(block_b, nullptr));
  rig.uses.commit(event(0));
  CHECK_EQ(driver.watched, 1u);
  CHECK(driver.callbacks[0].event == event(0));
  CHECK_EQ(driver.flushes, 0);
  CHECK(!rig.uses.polled());
  CHECK(rig.uses.invariants_hold());
  fake(event(0)).status = CL_COMPLETE;
  fire(0u);
  CHECK_EQ(woken, 1u);
  rig.uses.settle();
  CHECK_EQ(held(0), 0);
  CHECK_EQ(rig.uses.count(), 0u);
  rig.used(block_b, 1u);
  CHECK_EQ(driver.watched, 1u);
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, memory_let_go_of_has_each_command_still_to_run_flushed_and_watched_once_and_each_later_one_as_it_comes)
{ Rig rig;
  CHECK(rig.uses.stage(block_a, nullptr));
  CHECK(rig.uses.stage(block_a, nullptr));
  rig.uses.commit(event(0));
  rig.used(block_b, 1u);
  rig.used(block_a, 2u);
  CHECK_EQ(driver.watched, 0u);
  rig.uses.watch(block_a);
  CHECK_EQ(driver.watched, 2u);
  CHECK(driver.callbacks[0].event == event(2));
  CHECK(driver.callbacks[1].event == event(0));
  CHECK_EQ(driver.flushes, 2);
  CHECK(driver.flushed == driver.queue);
  CHECK(rig.uses.invariants_hold());
  rig.uses.watch(block_a);
  rig.uses.watch(block_b + 0x10u);
  CHECK_EQ(driver.watched, 2u);
  rig.used(block_a, 3u);
  CHECK_EQ(driver.watched, 3u);
  CHECK_EQ(driver.flushes, 3);
  rig.used(block_b, 4u);
  CHECK_EQ(driver.watched, 3u);
  CHECK(!rig.uses.polled());
  fake(event(2)).status = CL_COMPLETE;
  fire(0u);
  rig.uses.settle();
  CHECK(rig.uses.in_use(block_a));
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, a_command_staged_when_its_memory_is_let_go_of_is_watched_as_it_is_committed)
{ Rig rig;
  rig.used(block_a, 0u);
  CHECK(rig.uses.stage(block_a, nullptr));
  rig.uses.watch(block_a);
  CHECK_EQ(driver.watched, 1u);
  CHECK(rig.uses.invariants_hold());
  rig.uses.commit(event(1));
  CHECK_EQ(driver.watched, 2u);
  CHECK(driver.callbacks[1].event == event(1));
  CHECK_EQ(driver.flushes, 2);
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, a_command_no_callback_can_be_set_on_is_polled_for_until_it_has_run)
{ Rig rig;
  driver.callback_answer = CL_OUT_OF_RESOURCES;
  CHECK(rig.uses.stage(block_a, buffer(0)));
  CHECK(rig.uses.stage(block_b, buffer(1)));
  rig.uses.commit(event(0));
  CHECK(rig.uses.polled());
  CHECK_EQ(rig.signals.outstanding(), 0u);
  CHECK(rig.uses.invariants_hold());
  rig.uses.settle();
  CHECK(rig.uses.polled());
  fake(event(0)).status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(!rig.uses.polled());
  CHECK_EQ(held(0), 0);
  CHECK_EQ(held(1), 0);
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, a_session_that_cannot_be_woken_polls_for_what_it_waits_for_until_it_lets_go_of_everything)
{ driver = Driver{};
  av::FailingBlocks blocks;
  ClEventSignals    unbound(blocks);
  ClPointerUses     uses(blocks, unbound);
  CHECK(uses.stage(block_a, nullptr));
  uses.commit(event(0));
  uses.watch(block_a);
  CHECK_EQ(driver.flushes, 1);
  CHECK_EQ(driver.watched, 0u);
  CHECK(uses.polled());
  uses.release_all();
  CHECK(!uses.polled());
  CHECK(uses.invariants_hold()); }

TEST(cl_pointer_uses, a_use_with_no_event_is_neither_flushed_watched_nor_polled_for)
{ Rig rig;
  driver.event_retain = CL_OUT_OF_HOST_MEMORY;
  CHECK(rig.uses.stage(block_a, buffer(0)));
  rig.uses.commit(event(0));
  rig.uses.watch(block_a);
  CHECK_EQ(driver.watched, 0u);
  CHECK_EQ(driver.flushes, 0);
  CHECK(!rig.uses.polled());
  CHECK(rig.uses.invariants_hold()); }

TEST(cl_pointer_uses, a_command_whose_queue_is_not_known_is_watched_without_a_flush)
{ Rig rig;
  rig.used(block_a, 0u);
  rig.used(block_b, 1u);
  driver.queue_answer = CL_INVALID_EVENT;
  rig.uses.watch(block_a);
  driver.queue_answer = CL_SUCCESS;
  driver.queue = nullptr;
  rig.uses.watch(block_b);
  CHECK_EQ(driver.flushes, 0);
  CHECK_EQ(driver.watched, 2u); }
