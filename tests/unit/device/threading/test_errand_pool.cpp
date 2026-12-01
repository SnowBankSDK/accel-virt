#include "device/threading/errand.hpp"
#include "device/threading/errand_pool.hpp"
#include "device/threading/service_thread.hpp"
#include "harness/context/recording_context_plane.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/main_loop_pump.hpp"
#include "harness/host/mock_host.hpp"

#include <cstdint>

using av::ErrandPool;
using av::MockHost;
using av::Status;

namespace {

struct Tally {
    std::uint32_t ran = 0u;
    std::uint32_t finished = 0u;
    std::uint32_t destroyed = 0u;
    bool          last_ran = false;
};

class CountedErrand final : public av::Errand {
public:
    CountedErrand(ErrandPool<CountedErrand> &pool, av::ContextPlane &, Tally &tally, bool detached)
        : pool_(pool), tally_(tally)
    {
        if (detached) detach();
    }
    ~CountedErrand() { tally_.destroyed++; }

protected:
    void run() override { tally_.ran++; }
    void finish(bool ran) override
    {
        tally_.finished++;
        tally_.last_ran = ran;
        pool_.release(*this);
    }

private:
    ErrandPool<CountedErrand> &pool_;
    Tally                     &tally_;
};

struct Rig {
    Rig() : pool(host), service(host) { static_cast<void>(service.start()); }

    bool settle()
    {
        return av::pump_main_loop(host, [this] { return service.outstanding() == 0u; });
    }

    MockHost                  host;
    av::RecordingContextPlane plane;
    ErrandPool<CountedErrand> pool;
    av::ServiceThread         service;
    Tally                     tally;
};

}

TEST(errand_pool, a_detached_errand_runs_concludes_on_the_service_thread_and_returns_to_the_pool)
{ Rig rig;
  CHECK_EQ(rig.pool.live(), 0u);
  CHECK(rig.pool.invariants_hold());
  CHECK_STATUS(rig.pool.hand_off(rig.plane, rig.service, rig.tally, true), Status::ok);
  CHECK(rig.settle());
  CHECK_EQ(rig.tally.ran, 1u);
  CHECK_EQ(rig.tally.finished, 1u);
  CHECK(rig.tally.last_ran);
  CHECK_EQ(rig.tally.destroyed, 1u);
  CHECK_EQ(rig.pool.live(), 0u);
  CHECK(rig.pool.invariants_hold()); }

TEST(errand_pool, an_errand_that_answers_on_the_main_loop_returns_to_the_pool_from_there)
{ Rig rig;
  CHECK_STATUS(rig.pool.hand_off(rig.plane, rig.service, rig.tally, false), Status::ok);
  CHECK_STATUS(rig.pool.hand_off(rig.plane, rig.service, rig.tally, false), Status::ok);
  CHECK(rig.settle());
  CHECK_EQ(rig.tally.finished, 2u);
  CHECK_EQ(rig.tally.destroyed, 2u);
  CHECK_EQ(rig.pool.live(), 0u);
  CHECK_EQ(rig.plane.hand_offs(), 2u); }

TEST(errand_pool, a_refused_hand_off_is_returned_and_the_errand_neither_runs_nor_finishes)
{ Rig rig;
  rig.plane.refuse_hand_off_at(1u);
  CHECK_STATUS(rig.pool.hand_off(rig.plane, rig.service, rig.tally, true), Status::no_space);
  CHECK_EQ(rig.tally.ran, 0u);
  CHECK_EQ(rig.tally.finished, 0u);
  CHECK_EQ(rig.tally.destroyed, 1u);
  CHECK_EQ(rig.pool.live(), 0u);
  CHECK(rig.pool.invariants_hold()); }

TEST(errand_pool, a_stopped_service_thread_refuses_the_errand)
{ Rig rig;
  rig.service.stop();
  CHECK_STATUS(rig.pool.hand_off(rig.plane, rig.service, rig.tally, true), Status::invalid_state);
  CHECK_EQ(rig.tally.destroyed, 1u);
  CHECK_EQ(rig.pool.live(), 0u); }

TEST(errand_pool, no_lock_or_no_room_for_the_errand_is_no_memory_and_a_later_hand_off_still_works)
{ Rig rig;
  rig.host.fail_mutex_at(1u);
  CHECK_STATUS(rig.pool.hand_off(rig.plane, rig.service, rig.tally, true), Status::no_memory);
  CHECK_EQ(rig.pool.live(), 0u);
  CHECK(rig.pool.invariants_hold());
  rig.host.fail_allocation_at(1u);
  CHECK_STATUS(rig.pool.hand_off(rig.plane, rig.service, rig.tally, true), Status::no_memory);
  CHECK_EQ(rig.tally.destroyed, 0u);
  CHECK_EQ(rig.plane.hand_offs(), 0u);
  CHECK_STATUS(rig.pool.hand_off(rig.plane, rig.service, rig.tally, true), Status::ok);
  CHECK(rig.settle());
  CHECK_EQ(rig.tally.finished, 1u);
  CHECK_EQ(rig.pool.live(), 0u); }

TEST(errand_pool, the_pool_frees_its_lock_when_it_goes)
{ MockHost host;
  const std::uint32_t before = host.live_mutexes();
  {
      av::RecordingContextPlane plane;
      ErrandPool<CountedErrand> pool(host);
      av::ServiceThread         service(host);
      Tally                     tally;
      static_cast<void>(service.start());
      CHECK_STATUS(pool.hand_off(plane, service, tally, true), Status::ok);
      CHECK(av::pump_main_loop(host, [&service] { return service.outstanding() == 0u; }));
  }
  CHECK_EQ(host.live_mutexes(), before); }
