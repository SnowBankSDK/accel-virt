#include "core/support/object_storage.hpp"
#include "executor/opencl/cl_callback_owner.hpp"
#include "executor/opencl/cl_lent_records.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/stalling_ledger.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "harness/platform/outliving_blocks.hpp"

#include <cstdint>
#include <pthread.h>

using av::ClLentRecord;
using av::ClLentRecords;

namespace av {
struct ClLentRecordsProbe {
    static void the_driver_runs_every_callback(ClLentRecords &records)
    { records.slots_.object().for_each([](std::uint32_t, ClLentRecord &record) {
          if (record.lent()) record.returned();
      }); }
};
}

namespace {

constexpr std::uint64_t gib = 1ull << 30;

// An owner whose records carry a ledger's bytes, given back to the ledger when a callback returns them.
class LedgerOwner final : public av::ClCallbackOwner {
public:
    explicit LedgerOwner(av::ByteLedger &ledger) : ledger_(ledger) {}

    std::uint64_t lent(std::uint64_t bytes)
    { CHECK(ledger_.take(bytes));
      return bytes; }
    void returned(std::uint64_t carried) override { ledger_.give(carried); }

private:
    av::ByteLedger &ledger_;
};

struct Rig {
    Rig() : platform(), ledger(), owner(ledger), records(platform, owner) {}
    ~Rig() { av::ClLentRecordsProbe::the_driver_runs_every_callback(records); }
    Rig(const Rig &) = delete;
    Rig &operator=(const Rig &) = delete;

    av::MockPlatform   platform;
    av::StallingLedger ledger;
    LedgerOwner        owner;
    ClLentRecords      records;
};

void *returned_on_a_driver_thread(void *record)
{
    static_cast<ClLentRecord *>(record)->returned();
    return nullptr;
}

}

TEST(cl_lent_records, a_record_is_lent_bound_to_its_owner_and_serves_another_callback_only_once_its_own_has_run)
{ Rig rig;
  ClLentRecord *const first = rig.records.lend(rig.owner.lent(gib));
  ClLentRecord *const second = rig.records.lend(rig.owner.lent(2 * gib));
  CHECK(first != nullptr && second != nullptr && first != second);
  CHECK(first->lent() && second->lent());
  CHECK_EQ(rig.records.made(), 2u);
  CHECK_EQ(rig.records.carrying(), 2u);
  CHECK(rig.records.lends());
  CHECK(rig.records.invariants_hold());
  first->returned();
  CHECK_EQ(rig.ledger.used(), 2 * gib);
  CHECK_EQ(rig.records.carrying(), 1u);
  ClLentRecord *const third = rig.records.lend(rig.owner.lent(gib));
  CHECK(third == first);
  CHECK_EQ(rig.records.made(), 2u);
  CHECK(rig.records.invariants_hold()); }

TEST(cl_lent_records, retiring_counts_what_was_taken_away_and_the_late_callbacks_reach_nothing_of_the_owner)
{ Rig rig;
  ClLentRecord *const done = rig.records.lend(rig.owner.lent(gib));
  ClLentRecord *const held = rig.records.lend(rig.owner.lent(2 * gib));
  ClLentRecord *const also = rig.records.lend(rig.owner.lent(4 * gib));
  done->returned();
  CHECK_EQ(rig.records.retire(), 2u);
  CHECK_EQ(rig.records.retire(), 0u);
  CHECK_EQ(rig.records.carrying(), 0u);
  CHECK(rig.records.lends());
  CHECK_EQ(rig.ledger.used(), 6 * gib);
  held->returned();
  also->returned();
  CHECK_EQ(rig.ledger.used(), 6 * gib);
  CHECK_EQ(rig.records.late(), 2u);
  CHECK(!rig.records.lends());
  CHECK(rig.records.invariants_hold());
  rig.ledger.give(6 * gib); }

TEST(cl_lent_records, records_that_cannot_grow_refuse_and_stay_usable)
{ Rig rig;
  ClLentRecord *const first = rig.records.lend(rig.owner.lent(gib));
  CHECK(first != nullptr);
  rig.platform.fail_allocation_at(1u);
  std::uint32_t lent = 1u;
  while (rig.records.lend(rig.owner.lent(1u)) != nullptr) lent++;
  CHECK_EQ(rig.records.made(), lent);
  rig.platform.fail_allocation_at(0u);
  first->returned();
  CHECK(rig.records.lend(rig.owner.lent(1u)) == first);
  CHECK(rig.records.invariants_hold()); }

TEST(cl_lent_records, records_whose_callbacks_all_ran_are_freed_with_their_owner)
{ av::OutlivingBlocks blocks;
  av::VramLedger      ledger;
  ledger.learn(16 * gib);
  {
      LedgerOwner   owner(ledger);
      ClLentRecords records(blocks, owner);
      records.lend(owner.lent(gib))->returned();
      CHECK(blocks.live() != 0u);
  }
  CHECK_EQ(blocks.live(), 0u);
  CHECK_EQ(ledger.used(), 0u); }

TEST(cl_lent_records, records_the_driver_still_holds_outlive_their_owner_and_their_late_callbacks_reach_nothing_of_it)
{ av::OutlivingBlocks blocks;
  av::VramLedger      ledger;
  ledger.learn(16 * gib);
  ClLentRecord *held = nullptr;
  {
      LedgerOwner   owner(ledger);
      ClLentRecords records(blocks, owner);
      held = records.lend(owner.lent(gib));
  }
  CHECK(blocks.live() != 0u);
  CHECK(held->lent());
  CHECK_EQ(held->carried(), 0u);
  held->returned();
  CHECK(!held->lent());
  CHECK_EQ(held->late(), 1u);
  CHECK_EQ(ledger.used(), gib); }

TEST(cl_lent_records, records_that_end_while_a_callback_gives_back_through_their_owner_wait_for_it_to_leave)
{ av::OutlivingBlocks                 blocks;
  av::StallingLedger                  ledger;
  LedgerOwner                         owner(ledger);
  av::ObjectStorage<ClLentRecords>    storage;
  CHECK(storage.construct(blocks, owner) == av::Status::ok);
  ClLentRecord *const giving = storage.object().lend(owner.lent(gib));
  ledger.arm();
  pthread_t driver = {};
  CHECK_EQ(pthread_create(&driver, nullptr, &returned_on_a_driver_thread, giving), 0);
  CHECK(ledger.wait_inside());
  ledger.ending();
  storage.destroy();
  ledger.ended();
  CHECK_EQ(pthread_join(driver, nullptr), 0);
  CHECK(!ledger.saw_end());
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(blocks.live(), 0u); }
