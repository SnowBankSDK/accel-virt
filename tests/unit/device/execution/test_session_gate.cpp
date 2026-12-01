#include "core/support/status.hpp"
#include "device/context/context_signal.hpp"
#include "device/context/ring_consumer.hpp"
#include "device/execution/session_gate.hpp"
#include "device/fence/fence_interrupts.hpp"
#include "device/fence/fence_reporter.hpp"
#include "device/recording/wire_recorder.hpp"
#include "device/threading/worker.hpp"
#include "harness/executor/mock_context_execution.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/host_violation.hpp"
#include "harness/host/mock_host.hpp"
#include "proto/context/context_capacity.hpp"

#include <cstdint>

namespace context_capacity = av::context_capacity;
using av::ContextSignal;
using av::HostViolation;
using av::MockHost;
using av::SessionGate;
using av::Status;

namespace {

class Signals {
public:
    explicit Signals(MockHost &host)
        : interrupts_(host), recorder_(host), fences_(host, interrupts_, recorder_, 1u), execution_(host, fences_, 12u),
          ring_(host, fences_, execution_.batches()), worker_(host, ring_), first_(host, worker_, fences_),
          second_(host, worker_, fences_)
    {
    }
    ~Signals() { worker_.stop(); }

    ContextSignal &first() { return first_; }
    ContextSignal &second() { return second_; }

private:
    av::FenceInterrupts      interrupts_;
    av::WireRecorder         recorder_;
    av::FenceReporter        fences_;
    av::MockContextExecution execution_;
    av::RingConsumer         ring_;
    av::Worker               worker_;
    ContextSignal            first_;
    ContextSignal            second_;
};

struct Waiting {
    SessionGate  *gate;
    void         *wake;
    std::uint64_t end;
    bool          reached;
};

}

TEST(session_gate, before_it_is_initialized_nothing_attends_or_listens_and_it_cannot_close)
{ MockHost    host;
  Signals     signals(host);
  SessionGate gate(host);
  void       *wake = nullptr;
  CHECK_STATUS(host.create_event(wake), Status::ok);
  CHECK(!gate.ready());
  CHECK_STATUS(gate.attend(wake), Status::invalid_state);
  CHECK_STATUS(gate.listen(signals.first()), Status::invalid_state);
  gate.depart(wake);
  gate.forget(signals.first());
  gate.close();
  CHECK(!gate.closed());
  CHECK(gate.invariants_hold());
  host.destroy_event(wake); }

TEST(session_gate_reached, what_the_session_consumed_is_reached_at_once_and_a_closed_session_reaches_nothing_more)
{ MockHost    host;
  SessionGate gate(host);
  CHECK_STATUS(gate.initialize(), Status::ok);
  void *wake = nullptr;
  CHECK_STATUS(host.create_event(wake), Status::ok);
  CHECK(gate.reached(0u, 0u, nullptr));
  gate.consumed(96u);
  CHECK_EQ(gate.consumed(), 96u);
  CHECK(gate.reached(96u, 0u, nullptr));
  CHECK(!gate.reached(97u, UINT64_MAX, nullptr));
  CHECK(!gate.reached(97u, 0u, wake));
  gate.close();
  CHECK(gate.closed());
  CHECK(!gate.reached(97u, UINT64_MAX, wake));
  CHECK(gate.reached(96u, UINT64_MAX, wake));
  host.destroy_event(wake); }

TEST(session_gate_reached, a_lane_waiting_for_the_session_wakes_once_the_session_consumed_what_it_waits_for)
{ MockHost    host;
  SessionGate gate(host);
  CHECK_STATUS(gate.initialize(), Status::ok);
  void *wake = nullptr;
  CHECK_STATUS(host.create_event(wake), Status::ok);
  CHECK_STATUS(gate.attend(wake), Status::ok);
  Waiting waiting{&gate, wake, 128u, false};
  void   *thread = nullptr;
  CHECK_STATUS(host.start_thread([](void *context) {
                   auto *const w = static_cast<Waiting *>(context);
                   w->reached = w->gate->reached(w->end, UINT64_MAX, w->wake);
               },
                                 &waiting, thread),
               Status::ok);
  gate.consumed(128u);
  host.join_thread(thread);
  CHECK(waiting.reached);
  gate.depart(wake);
  host.destroy_event(wake); }

TEST(session_gate_reached, a_lane_waiting_for_a_session_that_closes_stops_waiting_without_reaching_it)
{ MockHost    host;
  SessionGate gate(host);
  CHECK_STATUS(gate.initialize(), Status::ok);
  void *wake = nullptr;
  CHECK_STATUS(host.create_event(wake), Status::ok);
  CHECK_STATUS(gate.attend(wake), Status::ok);
  Waiting waiting{&gate, wake, 128u, true};
  void   *thread = nullptr;
  CHECK_STATUS(host.start_thread([](void *context) {
                   auto *const w = static_cast<Waiting *>(context);
                   w->reached = w->gate->reached(w->end, UINT64_MAX, w->wake);
               },
                                 &waiting, thread),
               Status::ok);
  gate.withdraw();
  host.join_thread(thread);
  CHECK(!waiting.reached);
  CHECK(gate.closed());
  gate.depart(wake);
  host.destroy_event(wake); }

TEST(session_gate_attend, every_lane_has_a_place_to_wait_and_a_departed_lane_gives_its_place_back)
{ MockHost    host;
  SessionGate gate(host);
  CHECK_STATUS(gate.initialize(), Status::ok);
  void *wakes[context_capacity::lanes + 1u] = {};
  for (void *&wake : wakes) CHECK_STATUS(host.create_event(wake), Status::ok);
  for (std::uint32_t lane = 0u; lane < context_capacity::lanes; lane++) CHECK_STATUS(gate.attend(wakes[lane]), Status::ok);
  CHECK_STATUS(gate.attend(wakes[context_capacity::lanes]), Status::no_space);
  CHECK_STATUS(gate.attend(nullptr), Status::invalid_state);
  gate.depart(wakes[3]);
  CHECK_STATUS(gate.attend(wakes[context_capacity::lanes]), Status::ok);
  for (void *wake : wakes) host.destroy_event(wake); }

TEST(session_gate_listen, every_listener_is_raised_with_the_session_until_it_is_forgotten)
{ MockHost    host;
  Signals     signals(host);
  SessionGate gate(host);
  CHECK_STATUS(gate.initialize(), Status::ok);
  CHECK_STATUS(gate.listen(signals.first()), Status::ok);
  CHECK_STATUS(gate.listen(signals.second()), Status::ok);
  gate.raise();
  CHECK_EQ(signals.first().raised(), 1u);
  CHECK_EQ(signals.second().raised(), 1u);
  gate.forget(signals.first());
  CHECK(gate.invariants_hold());
  gate.raise();
  CHECK_EQ(signals.first().raised(), 1u);
  CHECK_EQ(signals.second().raised(), 2u); }

TEST(session_gate_listen, a_listener_past_the_session_and_all_its_lanes_finds_no_room)
{ MockHost    host;
  Signals     signals(host);
  SessionGate gate(host);
  CHECK_STATUS(gate.initialize(), Status::ok);
  for (std::uint32_t listener = 0u; listener < SessionGate::most_listeners; listener++)
      CHECK_STATUS(gate.listen(signals.first()), Status::ok);
  CHECK_STATUS(gate.listen(signals.second()), Status::no_space);
  gate.raise();
  CHECK_EQ(signals.first().raised(), SessionGate::most_listeners);
  CHECK_EQ(signals.second().raised(), 0u);
  CHECK(gate.invariants_hold()); }

TEST(session_gate_enter, says_when_another_runner_held_the_session_last)
{ MockHost    host;
  SessionGate gate(host);
  CHECK_STATUS(gate.initialize(), Status::ok);
  const int first = 0;
  const int second = 0;
  CHECK(!gate.enter(&first));
  gate.leave();
  CHECK(!gate.enter(&first));
  gate.leave();
  CHECK(!gate.enter(nullptr));
  gate.leave();
  CHECK(gate.enter(&second));
  gate.leave();
  CHECK(gate.enter(&first));
  gate.leave(); }

TEST(session_gate_withdraw, is_the_main_loop_s)
{ MockHost    host;
  SessionGate gate(host);
  CHECK_STATUS(gate.initialize(), Status::ok);
  void *thread = nullptr;
  CHECK_STATUS(host.start_thread([](void *context) { static_cast<SessionGate *>(context)->withdraw(); }, &gate, thread),
               Status::ok);
  host.join_thread(thread);
  CHECK(host.claim(HostViolation::main_loop_required));
  CHECK(gate.closed()); }
