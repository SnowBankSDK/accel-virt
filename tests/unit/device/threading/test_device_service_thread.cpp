#include "core/support/status.hpp"
#include "device/threading/errand.hpp"
#include "device/threading/service_thread.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/host_violation.hpp"
#include "harness/host/mock_host.hpp"

#include <atomic>
#include <cstdint>

using av::Errand;
using av::HostViolation;
using av::MockHost;
using av::ServiceThread;
using av::Status;

namespace {

constexpr std::uint32_t patience_ms = 5000u;

class SignallingErrand final : public Errand {
public:
    SignallingErrand(MockHost &host, void *done) : host_(host), done_(done) {}

    std::atomic<std::uint32_t> runs{0u};
    std::uint32_t              finishes = 0u;
    bool                       finished_ran = false;
    bool                       finished_on_main_loop = false;

private:
    void run() override
    {
        runs++;
        host_.signal_event(done_);
    }
    void finish(bool ran) override
    {
        finishes++;
        finished_ran = ran;
        finished_on_main_loop = host_.holds_main_loop();
    }

    MockHost &host_;
    void     *done_;
};

}

TEST(service_thread_conclude_done, concludes_on_the_main_loop_every_errand_the_thread_finished)
{ MockHost host;
  void    *done = nullptr;
  CHECK_STATUS(host.create_event(done), Status::ok);
  ServiceThread    service(host);
  SignallingErrand errand(host, done);
  CHECK_STATUS(service.start(), Status::ok);
  CHECK_STATUS(service.post(errand), Status::ok);
  host.wait_event(done);
  CHECK(host.wait_for_main_loop_work(1u, patience_ms));
  CHECK_EQ(errand.runs.load(), 1u);
  CHECK_EQ(errand.finishes, 0u);
  CHECK_EQ(service.outstanding(), 1u);
  service.conclude_done();
  CHECK_EQ(errand.finishes, 1u);
  CHECK(errand.finished_ran);
  CHECK_EQ(service.outstanding(), 0u);
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(errand.finishes, 1u);
  CHECK(service.invariants_hold());
  service.stop();
  CHECK_EQ(host.unclaimed_violations(), 0u);
  host.destroy_event(done); }

TEST(service_thread_conclude_done, before_the_thread_starts_has_nothing_to_conclude)
{ MockHost      host;
  ServiceThread service(host);
  service.conclude_done();
  CHECK_EQ(service.outstanding(), 0u);
  CHECK_EQ(host.unclaimed_violations(), 0u); }

TEST(service_thread_conclude_done, is_the_main_loop_s)
{ MockHost      host;
  ServiceThread service(host);
  void         *thread = nullptr;
  CHECK_STATUS(host.start_thread([](void *context) { static_cast<ServiceThread *>(context)->conclude_done(); }, &service,
                                 thread),
               Status::ok);
  host.join_thread(thread);
  CHECK(host.claim(HostViolation::main_loop_required)); }

TEST(service_thread_post, a_detached_errand_concludes_on_the_service_thread_and_asks_nothing_of_the_main_loop)
{ MockHost host;
  void    *done = nullptr;
  CHECK_STATUS(host.create_event(done), Status::ok);
  ServiceThread    service(host);
  SignallingErrand errand(host, done);
  errand.detach();
  CHECK_STATUS(service.start(), Status::ok);
  CHECK_STATUS(service.post(errand), Status::ok);
  service.stop();
  CHECK_EQ(errand.runs.load(), 1u);
  CHECK_EQ(errand.finishes, 1u);
  CHECK(errand.finished_ran);
  CHECK(!errand.finished_on_main_loop);
  CHECK_EQ(service.outstanding(), 0u);
  CHECK_EQ(host.run_main_loop(), 0u);
  host.destroy_event(done); }

TEST(service_thread_post, a_thread_not_started_takes_no_errand)
{ MockHost         host;
  void            *done = nullptr;
  CHECK_STATUS(host.create_event(done), Status::ok);
  ServiceThread    service(host);
  SignallingErrand errand(host, done);
  CHECK(!service.running());
  CHECK_STATUS(service.post(errand), Status::invalid_state);
  CHECK_EQ(service.outstanding(), 0u);
  host.destroy_event(done); }

// The teardown race: the thread scheduled the conclusion and the service stopped before the main loop came round.
// The conclusion is made by the stop, and nothing of the service stays with the host to run later.
TEST(service_thread_stop, a_conclusion_scheduled_and_not_yet_made_is_made_by_the_stop_and_its_run_withdrawn)
{ MockHost host;
  void    *done = nullptr;
  CHECK_STATUS(host.create_event(done), Status::ok);
  { ServiceThread    service(host);
    SignallingErrand errand(host, done);
    CHECK_STATUS(service.start(), Status::ok);
    CHECK_STATUS(service.post(errand), Status::ok);
    CHECK(host.wait_for_main_loop_work(1u, 5000u));
    CHECK_EQ(errand.finishes, 0u);
    service.stop();
    CHECK_EQ(errand.finishes, 1u);
    CHECK(errand.finished_ran);
    CHECK(errand.finished_on_main_loop);
    CHECK_EQ(service.outstanding(), 0u);
    CHECK_EQ(host.withdrawn_main_loop_calls(), 1u);
    CHECK(!host.wait_for_main_loop_work(1u, 0u));
    CHECK_EQ(host.run_main_loop(), 0u);
    CHECK_EQ(errand.finishes, 1u); }
  CHECK_EQ(host.live_main_loop_calls(), 0u);
  host.destroy_event(done); }

TEST(service_thread_start, a_host_with_no_room_for_the_conclusion_call_starts_nothing)
{ MockHost      host;
  ServiceThread service(host);
  host.fail_main_loop_call_at(1u);
  CHECK_STATUS(service.start(), Status::no_memory);
  CHECK(!service.running());
  CHECK_EQ(host.live_main_loop_calls(), 0u);
  CHECK_EQ(host.live_mutexes(), 0u);
  CHECK_EQ(host.live_events(), 0u);
  CHECK_STATUS(service.start(), Status::ok); }
