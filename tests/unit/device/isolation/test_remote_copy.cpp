#include "core/support/status.hpp"
#include "device/abi/av_executor.h"
#include "device/isolation/remote_copy.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"
#include "proto/renderer/copy_surface_message.hpp"
#include "proto/resources/surface_pair.hpp"

#include <cstdint>
#include <cstring>
#include <thread>

using av::CopySurfaceMessage;
using av::MockHost;
using av::RemoteCopy;
using av::Status;
using av::SurfacePair;

namespace av {

struct RemoteCopyProbe {
    static void signal(RemoteCopy &copy) { copy.host_.signal_event(copy.concluded_); }
    static void post_unadmitted(RemoteCopy &copy, bool posted)
    {
        copy.phase_ = posted ? RemoteCopy::Phase::posted : RemoteCopy::Phase::idle;
    }
    static void number(RemoteCopy &copy, std::uint64_t sequence) { copy.sequence_ = sequence; }
    static void take(RemoteCopy &copy) { copy.phase_ = RemoteCopy::Phase::taken; }
    static void *lock(RemoteCopy &copy) { return copy.lock_; }
    static void *event(RemoteCopy &copy) { return copy.concluded_; }
    static void name_event(RemoteCopy &copy, void *event) { copy.concluded_ = event; }
    static Status open_call(RemoteCopy &copy, HostRoutine routine) { return copy.send_call_.open(routine, &copy); }
    static void   close_call(RemoteCopy &copy) { copy.send_call_.close(); }
};

}

using av::RemoteCopyProbe;

namespace {

constexpr std::uint64_t started_at = 1000u;
constexpr std::uint32_t wait_ms = 50u;
constexpr std::uint64_t deadline = started_at + std::uint64_t{wait_ms} * 1000000u;
constexpr std::uint32_t patience_ms = 5000u;
constexpr AvCopyRegion  region = {1u, 2u, 3u, 4u, 5u, 6u};

void count_send(void *sends) { (*static_cast<std::uint32_t *>(sends))++; }

class Rig {
public:
    Rig() : sends(0u), copy(host), copied(false), waiter_() { host.set_clock(started_at); }
    ~Rig() { join(); }

    Status open()
    {
        const Status made = copy.initialize(&count_send, &sends);
        copy.admit();
        return made;
    }
    void ask()
    {
        waiter_ = std::thread([this] { copied = copy.copy(SurfacePair(9u, 10u), &region, 1u, wait_ms); });
        CHECK(host.wait_for_main_loop_work(1u, patience_ms));
        CHECK_EQ(host.run_main_loop(), 1u);
    }
    bool take(std::uint32_t &length) { return copy.take(body, sizeof body, length); }
    void take()
    {
        std::uint32_t length = 0u;
        CHECK(take(length));
    }
    bool join()
    {
        if (waiter_.joinable()) waiter_.join();
        return copied;
    }

    MockHost      host;
    std::uint32_t sends;
    RemoteCopy    copy;
    bool          copied;
    std::uint8_t  body[CopySurfaceMessage::max_length] = {};

private:
    std::thread waiter_;
};

}

TEST(remote_copy, a_copy_is_taken_on_the_main_loop_and_ends_with_the_answer_to_its_sequence)
{ Rig rig;
  CHECK_STATUS(rig.open(), Status::ok);
  CHECK(rig.copy.invariants_hold());
  rig.ask();
  CHECK_EQ(rig.sends, 1u);
  std::uint32_t length = 0u;
  CHECK(!rig.copy.take(rig.body, 1u, length));
  CHECK(rig.take(length));
  CopySurfaceMessage message;
  CHECK_STATUS(message.decode(rig.body, length, 0u), Status::ok);
  CHECK(message.surfaces() == SurfacePair(9u, 10u));
  CHECK_EQ(message.count(), 1u);
  CHECK_EQ(message.regions()[0].source_x(), 1u);
  CHECK_EQ(message.regions()[0].source_y(), 2u);
  CHECK_EQ(message.regions()[0].destination_x(), 3u);
  CHECK_EQ(message.regions()[0].destination_y(), 4u);
  CHECK_EQ(message.regions()[0].width(), 5u);
  CHECK_EQ(message.regions()[0].height(), 6u);
  CHECK(!rig.take(length));
  rig.copy.sent(41u);
  CHECK(rig.copy.invariants_hold());
  CHECK(!rig.copy.answer(42u, true));
  CHECK(rig.copy.answer(41u, true));
  CHECK(!rig.copy.answer(41u, true));
  CHECK(rig.join());
  CHECK_EQ(rig.host.logged(), 0u);
  CHECK(rig.copy.invariants_hold()); }

TEST(remote_copy, a_refusal_or_a_failure_ends_the_wait_and_the_next_copy_is_taken)
{ Rig rig;
  CHECK_STATUS(rig.open(), Status::ok);
  rig.ask();
  rig.take();
  rig.copy.sent(41u);
  CHECK(rig.copy.answer(41u, false));
  CHECK(!rig.join());
  rig.ask();
  rig.copy.fail();
  CHECK(!rig.join());
  rig.ask();
  rig.take();
  rig.copy.fail();
  CHECK(!rig.join());
  rig.copy.fail();
  rig.ask();
  rig.take();
  rig.copy.sent(44u);
  CHECK(rig.copy.answer(44u, true));
  CHECK(rig.join());
  CHECK_EQ(rig.sends, 4u); }

TEST(remote_copy, a_wait_that_runs_out_withdraws_the_copy_whether_it_was_sent_or_not)
{ Rig rig;
  CHECK_STATUS(rig.open(), Status::ok);
  rig.ask();
  rig.host.set_clock(deadline);
  CHECK(!rig.join());
  std::uint32_t length = 0u;
  CHECK(!rig.take(length));
  rig.host.set_clock(started_at);
  rig.ask();
  rig.take();
  rig.host.set_clock(deadline);
  CHECK(!rig.join());
  rig.copy.sent(41u);
  CHECK(!rig.copy.answer(41u, true));
  CHECK(rig.copy.invariants_hold());
  rig.host.set_clock(started_at);
  rig.ask();
  rig.copy.sent(41u);
  CHECK(!rig.copy.answer(41u, true));
  rig.take();
  rig.copy.sent(42u);
  CHECK(!rig.copy.answer(41u, false));
  CHECK(rig.copy.answer(42u, true));
  CHECK(rig.join()); }

TEST(remote_copy, the_first_wait_that_runs_out_is_logged_with_how_far_the_copy_came)
{ { Rig rig;
    CHECK_STATUS(rig.open(), Status::ok);
    rig.ask();
    rig.host.set_clock(deadline);
    CHECK(!rig.join());
    CHECK_EQ(rig.host.logged(), 1u);
    CHECK(std::strstr(rig.host.last_log(), "had not sent it") != nullptr); }
  Rig rig;
  CHECK_STATUS(rig.open(), Status::ok);
  for (std::uint32_t round = 0u; round < 2u; round++) {
      rig.host.set_clock(started_at);
      rig.ask();
      rig.take();
      rig.copy.sent(41u + round);
      rig.host.set_clock(deadline);
      CHECK(!rig.join());
      CHECK_EQ(rig.host.logged(), 1u);
      CHECK(std::strstr(rig.host.last_log(), "had not answered request 41") != nullptr);
  } }

TEST(remote_copy, one_destroyed_with_its_send_still_owed_withdraws_it)
{ MockHost      host;
  std::uint32_t sends = 0u;
  {
      RemoteCopy copy(host);
      CHECK_STATUS(copy.initialize(&count_send, &sends), Status::ok);
      copy.admit();
      CHECK(!copy.copy(SurfacePair(9u, 10u), &region, 1u, 0u));
  }
  CHECK_EQ(host.withdrawn_main_loop_calls(), 1u);
  CHECK_EQ(host.run_main_loop(), 0u);
  CHECK_EQ(sends, 0u); }

TEST(remote_copy, one_abandoned_is_refused_and_leaves_its_lock_and_event_to_the_thread_that_may_still_ask)
{ MockHost      host;
  std::uint32_t sends = 0u;
  void         *lock = nullptr;
  void         *event = nullptr;
  {
      RemoteCopy copy(host);
      CHECK_STATUS(copy.initialize(&count_send, &sends), Status::ok);
      copy.admit();
      lock = RemoteCopyProbe::lock(copy);
      event = RemoteCopyProbe::event(copy);
      copy.abandon();
      CHECK(!copy.copy(SurfacePair(9u, 10u), &region, 1u, wait_ms));
  }
  CHECK_EQ(host.live_mutexes(), 1u);
  CHECK_EQ(host.live_events(), 1u);
  CHECK_EQ(host.live_main_loop_calls(), 0u);
  CHECK_EQ(sends, 0u);
  host.destroy_event(event);
  host.destroy_mutex(lock); }

TEST(remote_copy, a_signal_left_from_an_earlier_copy_does_not_end_the_wait)
{ Rig rig;
  CHECK_STATUS(rig.open(), Status::ok);
  RemoteCopyProbe::signal(rig.copy);
  rig.ask();
  CHECK(rig.host.wait_for_deadline_after(started_at, patience_ms));
  rig.take();
  rig.copy.sent(41u);
  CHECK(rig.copy.answer(41u, true));
  CHECK(rig.join()); }

TEST(remote_copy, a_second_copy_is_refused_while_one_is_out)
{ Rig rig;
  CHECK_STATUS(rig.open(), Status::ok);
  rig.ask();
  CHECK(!rig.copy.copy(SurfacePair(11u, 12u), &region, 1u, wait_ms));
  rig.take();
  CHECK(!rig.copy.copy(SurfacePair(11u, 12u), &region, 1u, wait_ms));
  rig.copy.sent(41u);
  CHECK(rig.copy.answer(41u, true));
  CHECK(rig.join());
  CHECK_EQ(rig.sends, 1u); }

TEST(remote_copy, refusing_ends_the_copy_out_and_every_later_one_until_copies_are_admitted_again)
{ Rig rig;
  CHECK_STATUS(rig.open(), Status::ok);
  rig.ask();
  rig.copy.refuse();
  CHECK(!rig.join());
  CHECK(rig.copy.invariants_hold());
  CHECK(!rig.copy.copy(SurfacePair(9u, 10u), &region, 1u, wait_ms));
  CHECK_EQ(rig.sends, 1u);
  rig.copy.admit();
  rig.ask();
  rig.take();
  rig.copy.sent(41u);
  CHECK(rig.copy.answer(41u, true));
  CHECK(rig.join()); }

TEST(remote_copy, what_no_message_can_carry_is_refused_and_nothing_is_scheduled)
{ Rig rig;
  CHECK_STATUS(rig.open(), Status::ok);
  const AvCopyRegion  empty = {0u, 0u, 0u, 0u, 0u, 1u};
  static AvCopyRegion many[CopySurfaceMessage::max_regions + 1u];
  for (AvCopyRegion &each : many) each = region;
  CHECK(!rig.copy.copy(SurfacePair(0u, 10u), &region, 1u, wait_ms));
  CHECK(!rig.copy.copy(SurfacePair(9u, 0u), &region, 1u, wait_ms));
  CHECK(!rig.copy.copy(SurfacePair(9u, 10u), nullptr, 1u, wait_ms));
  CHECK(!rig.copy.copy(SurfacePair(9u, 10u), &region, 0u, wait_ms));
  CHECK(!rig.copy.copy(SurfacePair(9u, 10u), &empty, 1u, wait_ms));
  CHECK(!rig.copy.copy(SurfacePair(9u, 10u), many, CopySurfaceMessage::max_regions + 1u, wait_ms));
  CHECK_EQ(rig.host.run_main_loop(), 0u); }

TEST(remote_copy, without_a_lock_an_event_or_a_main_loop_call_it_holds_nothing_and_copies_nothing)
{ Rig rig;
  for (std::uint32_t nth = 0u; nth < 3u; nth++) {
      if (nth == 0u) rig.host.fail_mutex_at(1u);
      if (nth == 1u) rig.host.fail_event_at(1u);
      if (nth == 2u) rig.host.fail_main_loop_call_at(1u);
      CHECK_STATUS(rig.open(), Status::no_memory);
      CHECK_EQ(rig.host.live_mutexes(), 0u);
      CHECK_EQ(rig.host.live_events(), 0u);
      CHECK_EQ(rig.host.live_main_loop_calls(), 0u);
      CHECK(!rig.copy.copy(SurfacePair(9u, 10u), &region, 1u, wait_ms));
      CHECK(!rig.copy.answer(0u, true));
      rig.copy.fail();
      rig.copy.refuse();
      CHECK(rig.copy.invariants_hold());
  }
  CHECK_STATUS(rig.open(), Status::ok);
  CHECK_STATUS(rig.open(), Status::ok);
  CHECK_EQ(rig.host.live_mutexes(), 1u);
  CHECK_EQ(rig.host.live_events(), 1u); }

TEST(remote_copy_invariants, a_copy_out_while_none_is_admitted_or_a_number_with_none_sent_breaks_them)
{ MockHost      host;
  std::uint32_t sends = 0u;
  RemoteCopy    copy(host);
  RemoteCopyProbe::post_unadmitted(copy, true);
  CHECK(!copy.invariants_hold());
  RemoteCopyProbe::post_unadmitted(copy, false);
  RemoteCopyProbe::name_event(copy, &sends);
  CHECK(!copy.invariants_hold());
  RemoteCopyProbe::name_event(copy, nullptr);
  CHECK_STATUS(RemoteCopyProbe::open_call(copy, &count_send), Status::ok);
  CHECK(!copy.invariants_hold());
  RemoteCopyProbe::close_call(copy);
  CHECK(copy.invariants_hold());
  CHECK_STATUS(copy.initialize(&count_send, &sends), Status::ok);
  RemoteCopyProbe::post_unadmitted(copy, true);
  CHECK(!copy.invariants_hold());
  RemoteCopyProbe::take(copy);
  CHECK(!copy.invariants_hold());
  RemoteCopyProbe::post_unadmitted(copy, false);
  RemoteCopyProbe::number(copy, 5u);
  CHECK(!copy.invariants_hold());
  RemoteCopyProbe::number(copy, 0u);
  CHECK(copy.invariants_hold()); }
