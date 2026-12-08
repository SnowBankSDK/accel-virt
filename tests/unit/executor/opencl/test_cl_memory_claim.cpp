#include "executor/opencl/cl_memory_claim.hpp"
#include "executor/opencl/cl_device_memory.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <CL/cl.h>

#include <cstdint>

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
