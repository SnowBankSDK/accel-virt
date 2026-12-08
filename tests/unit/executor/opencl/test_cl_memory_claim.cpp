#include "executor/opencl/cl_memory_claim.hpp"
#include "executor/opencl/cl_device_memory.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/stalling_ledger.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <CL/cl.h>

#include <cstdint>
#include <pthread.h>

using av::ClMemoryClaim;

namespace {

constexpr std::uint64_t gib = 1ull << 30;

struct Rig {
    Rig() : blocks(), ledger(), memory(blocks)
    { ledger.learn(16 * gib);
      memory.bind(&ledger, nullptr); }

    std::uint64_t claim(std::uint64_t bytes)
    { std::uint64_t claimed = 0u;
      CHECK_EQ(memory.claim(CL_MEM_READ_WRITE, bytes, claimed), CL_SUCCESS);
      return claimed; }

    av::FailingBlocks   blocks;
    av::VramLedger      ledger;
    av::ClDeviceMemory  memory;
};

void *destroyed_on_a_driver_thread(void *record)
{
    static_cast<ClMemoryClaim *>(record)->destroyed();
    return nullptr;
}

}

TEST(cl_memory_claim, a_record_no_memory_owns_is_neither_lent_nor_claimed_and_a_callback_into_it_does_nothing)
{ ClMemoryClaim record;
  CHECK(!record.lent());
  CHECK_EQ(record.claimed(), 0u);
  CHECK(record.invariants_hold());
  record.destroyed();
  CHECK(!record.lent());
  CHECK(record.invariants_hold()); }

TEST(cl_memory_claim, a_lent_record_carries_its_claim_until_it_is_retired_and_stays_lent_to_the_driver)
{ Rig rig;
  ClMemoryClaim record;
  record.bind(rig.memory);
  record.lend(5u);
  CHECK(record.lent());
  CHECK_EQ(record.claimed(), 5u);
  CHECK(record.invariants_hold());
  CHECK_EQ(record.retire(), 5u);
  CHECK_EQ(record.retire(), 0u);
  CHECK(record.lent());
  CHECK_EQ(record.claimed(), 0u);
  CHECK(record.invariants_hold());
  CHECK_EQ(record.take_back(), 0u);
  CHECK(!record.lent());
  record.lend(9u);
  CHECK_EQ(record.take_back(), 9u);
  CHECK(!record.lent());
  CHECK(record.invariants_hold()); }

TEST(cl_memory_claim, the_driver_s_callback_gives_the_claim_to_its_owner_once_and_frees_the_record)
{ Rig rig;
  const std::uint64_t first = rig.claim(gib);
  static_cast<void>(rig.claim(2 * gib));
  CHECK_EQ(rig.ledger.used(), 3 * gib);
  ClMemoryClaim record;
  record.bind(rig.memory);
  record.lend(first);
  record.destroyed();
  CHECK_EQ(rig.ledger.used(), 2 * gib);
  CHECK(!record.lent());
  CHECK_EQ(record.claimed(), 0u);
  record.destroyed();
  CHECK_EQ(rig.ledger.used(), 2 * gib);
  CHECK(record.invariants_hold()); }

TEST(cl_memory_claim, a_callback_after_the_claim_was_retired_gives_back_nothing_but_frees_the_record)
{ Rig rig;
  const std::uint64_t claimed = rig.claim(gib);
  ClMemoryClaim record;
  record.bind(rig.memory);
  record.lend(claimed);
  CHECK_EQ(record.retire(), gib);
  record.destroyed();
  CHECK_EQ(rig.ledger.used(), gib);
  CHECK(!record.lent());
  CHECK(record.invariants_hold()); }

TEST(cl_memory_claim, settling_a_record_no_callback_is_giving_back_through_returns_at_once)
{ Rig rig;
  ClMemoryClaim record;
  record.settle();
  record.bind(rig.memory);
  record.lend(rig.claim(gib));
  record.settle();
  CHECK(record.lent());
  CHECK_EQ(record.claimed(), gib);
  CHECK_EQ(record.take_back(), gib);
  rig.memory.unclaim(gib); }

TEST(cl_memory_claim, settling_waits_until_a_callback_that_took_the_claim_has_given_it_back_and_left)
{ av::FailingBlocks  blocks;
  av::StallingLedger ledger;
  av::ClDeviceMemory memory(blocks);
  memory.bind(&ledger, nullptr);
  std::uint64_t claimed = 0u;
  CHECK_EQ(memory.claim(CL_MEM_READ_WRITE, gib, claimed), CL_SUCCESS);
  ClMemoryClaim record;
  record.bind(memory);
  record.lend(claimed);
  ledger.arm();
  pthread_t driver = {};
  CHECK_EQ(pthread_create(&driver, nullptr, &destroyed_on_a_driver_thread, &record), 0);
  CHECK(ledger.wait_inside());
  CHECK(record.lent());
  CHECK(record.invariants_hold());
  CHECK_EQ(record.retire(), 0u);
  ledger.ending();
  record.settle();
  ledger.ended();
  CHECK_EQ(pthread_join(driver, nullptr), 0);
  CHECK(!ledger.saw_end());
  CHECK(!record.lent());
  CHECK_EQ(ledger.used(), 0u);
  CHECK(record.invariants_hold()); }
