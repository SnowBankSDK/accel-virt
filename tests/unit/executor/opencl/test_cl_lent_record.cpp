#include "executor/opencl/cl_callback_owner.hpp"
#include "executor/opencl/cl_lent_record.hpp"
#include "harness/executor/stalling_ledger.hpp"
#include "harness/framework/test_registry.hpp"

#include <CL/cl.h>

#include <cstdint>
#include <pthread.h>

using av::ClLentRecord;

namespace av {
struct ClLentRecordProbe {
    static void carried_while_free(ClLentRecord &record) { record.carried_ = 3u; }
    static void lent_with_no_owner(ClLentRecord &record) { record.state_ = 1u; }
};
}

namespace {

constexpr std::uint64_t gib = 1ull << 30;

// An owner whose claims are a ledger's bytes: what a callback gives back goes to the ledger, and a StallingLedger holds
// the callback inside the owner for as long as a test needs.
class LedgerOwner final : public av::ClCallbackOwner {
public:
    explicit LedgerOwner(av::ByteLedger &ledger) : ledger_(ledger), returns_(0u) {}

    std::uint64_t lent(std::uint64_t bytes)
    { CHECK(ledger_.take(bytes));
      return bytes; }
    void returned(std::uint64_t carried) override
    { ledger_.give(carried);
      __atomic_fetch_add(&returns_, 1u, __ATOMIC_RELAXED); }
    std::uint32_t returns() const { return __atomic_load_n(&returns_, __ATOMIC_RELAXED); }

private:
    av::ByteLedger &ledger_;
    std::uint32_t   returns_;
};

struct Rig {
    Rig() : ledger(), owner(ledger) {}

    av::StallingLedger ledger;
    LedgerOwner        owner;
};

void *returned_on_a_driver_thread(void *record)
{
    static_cast<ClLentRecord *>(record)->returned();
    return nullptr;
}

}

TEST(cl_lent_record, a_record_no_owner_bound_is_neither_lent_nor_carrying_and_a_callback_into_it_does_nothing)
{ ClLentRecord record;
  CHECK(!record.lent());
  CHECK_EQ(record.carried(), 0u);
  CHECK(record.invariants_hold());
  record.returned();
  CHECK(!record.lent());
  CHECK_EQ(record.late(), 0u);
  CHECK(record.invariants_hold()); }

TEST(cl_lent_record, a_lent_record_carries_until_it_is_retired_and_stays_lent_to_the_driver)
{ Rig rig;
  ClLentRecord record;
  record.bind(rig.owner);
  record.lend(5u);
  CHECK(record.lent());
  CHECK_EQ(record.carried(), 5u);
  CHECK(record.invariants_hold());
  CHECK_EQ(record.retire(), 5u);
  CHECK_EQ(record.retire(), 0u);
  CHECK(record.lent());
  CHECK_EQ(record.carried(), 0u);
  CHECK(record.invariants_hold());
  CHECK_EQ(record.take_back(), 0u);
  CHECK(!record.lent());
  record.lend(9u);
  CHECK_EQ(record.take_back(), 9u);
  CHECK(!record.lent());
  CHECK(record.invariants_hold()); }

TEST(cl_lent_record, the_driver_s_callback_gives_what_it_carries_to_its_owner_once_and_frees_the_record)
{ Rig rig;
  ClLentRecord record;
  record.bind(rig.owner);
  record.lend(rig.owner.lent(gib));
  static_cast<void>(rig.owner.lent(2 * gib));
  CHECK_EQ(rig.ledger.used(), 3 * gib);
  record.returned();
  CHECK_EQ(rig.ledger.used(), 2 * gib);
  CHECK_EQ(rig.owner.returns(), 1u);
  CHECK(!record.lent());
  CHECK_EQ(record.carried(), 0u);
  CHECK_EQ(record.late(), 0u);
  record.returned();
  CHECK_EQ(rig.ledger.used(), 2 * gib);
  CHECK_EQ(rig.owner.returns(), 1u);
  CHECK_EQ(record.late(), 1u);
  CHECK(record.invariants_hold()); }

TEST(cl_lent_record, a_callback_after_its_record_was_retired_reaches_no_owner_counts_itself_late_and_frees_the_record)
{ Rig rig;
  ClLentRecord record;
  record.bind(rig.owner);
  record.lend(rig.owner.lent(gib));
  CHECK_EQ(record.retire(), gib);
  record.returned();
  CHECK_EQ(rig.owner.returns(), 0u);
  CHECK_EQ(rig.ledger.used(), gib);
  CHECK_EQ(record.late(), 1u);
  CHECK(!record.lent());
  CHECK(record.invariants_hold()); }

TEST(cl_lent_record, the_memory_and_event_callbacks_the_driver_is_handed_both_return_the_record)
{ Rig rig;
  ClLentRecord record;
  record.bind(rig.owner);
  record.lend(rig.owner.lent(gib));
  av_cl_lent_memory_freed(nullptr, &record);
  CHECK_EQ(rig.owner.returns(), 1u);
  CHECK(!record.lent());
  record.lend(rig.owner.lent(gib));
  av_cl_lent_event_reached(nullptr, CL_COMPLETE, &record);
  CHECK_EQ(rig.owner.returns(), 2u);
  CHECK(!record.lent());
  CHECK_EQ(rig.ledger.used(), 0u); }

TEST(cl_lent_record, settling_a_record_no_callback_is_giving_back_through_returns_at_once)
{ Rig rig;
  ClLentRecord record;
  record.settle();
  record.bind(rig.owner);
  record.lend(rig.owner.lent(gib));
  record.settle();
  CHECK(record.lent());
  CHECK_EQ(record.carried(), gib);
  CHECK_EQ(record.take_back(), gib);
  rig.ledger.give(gib); }

TEST(cl_lent_record, settling_waits_until_a_callback_that_took_what_the_record_carried_has_given_it_back_and_left)
{ Rig rig;
  ClLentRecord record;
  record.bind(rig.owner);
  record.lend(rig.owner.lent(gib));
  rig.ledger.arm();
  pthread_t driver = {};
  CHECK_EQ(pthread_create(&driver, nullptr, &returned_on_a_driver_thread, &record), 0);
  CHECK(rig.ledger.wait_inside());
  CHECK(record.lent());
  CHECK(record.invariants_hold());
  CHECK_EQ(record.retire(), 0u);
  rig.ledger.ending();
  record.settle();
  rig.ledger.ended();
  CHECK_EQ(pthread_join(driver, nullptr), 0);
  CHECK(!rig.ledger.saw_end());
  CHECK(!record.lent());
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK(record.invariants_hold()); }

TEST(cl_lent_record, the_invariant_catches_a_free_record_carrying_something_and_an_unbound_one_lent)
{ Rig rig;
  ClLentRecord free;
  free.bind(rig.owner);
  CHECK(free.invariants_hold());
  av::ClLentRecordProbe::carried_while_free(free);
  CHECK(!free.invariants_hold());
  ClLentRecord unbound;
  av::ClLentRecordProbe::lent_with_no_owner(unbound);
  CHECK(!unbound.invariants_hold()); }
