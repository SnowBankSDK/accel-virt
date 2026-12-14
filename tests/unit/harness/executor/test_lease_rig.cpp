#include "executor/vram_ledger.hpp"
#include "harness/executor/lease_rig.hpp"
#include "harness/executor/moving_budget_source.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/submission/lease_record.hpp"

#include <cstdint>

namespace {

constexpr std::uint64_t kib = 1ull << 10;
constexpr std::uint64_t gib = 1ull << 30;
constexpr std::uint64_t card = 16 * gib;
constexpr std::uint64_t room = 64 * kib;
constexpr std::uint64_t nothing[av::LeaseRecord::kinds] = {0u, 0u};

}

TEST(lease_rig, the_room_stays_what_was_asked_for_whatever_the_drivers_budget_does)
{ av::VramLedger         ledger;
  av::MovingBudgetSource driver;
  driver.budget = 2 * gib;
  driver.usage = gib;
  ledger.learn(card);
  static_cast<void>(ledger.follow(&driver));
  CHECK(ledger.take(0u));
  {
      av::LeaseRig lease(&ledger, nullptr, room, nothing);
      CHECK_EQ(lease.room(), room);
      const std::uint64_t budgets[3] = {driver.usage + 2u * room, driver.usage + room / 2u, 10 * card};
      for (const std::uint64_t budget : budgets) {
          driver.budget = budget;
          ledger.reserve_vram(0u);
          CHECK(ledger.take(0u));
          CHECK_EQ(lease.room(), room);
      }
      CHECK_EQ(lease.in_use(), 0u);
      CHECK(lease.admit(room));
      CHECK(!lease.admit(1u));
  }
  CHECK_EQ(ledger.used(), 0u);
  driver.budget = driver.usage + gib;
  CHECK(ledger.take(0u));
  CHECK_EQ(ledger.free_bytes(), gib); }
