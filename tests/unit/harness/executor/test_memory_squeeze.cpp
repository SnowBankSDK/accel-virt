#include "executor/host_ram_ledger.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/fake_memory_gauge.hpp"
#include "harness/executor/memory_squeeze.hpp"
#include "harness/executor/moving_budget_source.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

namespace {

constexpr std::uint64_t mib = 1ull << 20;
constexpr std::uint64_t gib = 1ull << 30;
constexpr std::uint64_t card = 16 * gib;

}

TEST(memory_squeeze, a_budget_that_drops_between_the_squeeze_and_the_next_take_leaves_no_room)
{ av::VramLedger         ledger;
  av::MovingBudgetSource driver;
  driver.budget = card;
  driver.usage = 0u;
  ledger.learn(card);
  static_cast<void>(ledger.follow(&driver));
  CHECK(ledger.take(0u));
  {
      const av::MemorySqueeze squeeze(ledger);
      driver.budget = gib;
      ledger.reserve_vram(0u);
      CHECK(!ledger.take(1u));
      CHECK_EQ(ledger.free_bytes(), 0u);
  }
  CHECK_EQ(ledger.used(), 0u);
  CHECK(ledger.take(0u));
  CHECK_EQ(ledger.free_bytes(), gib); }

TEST(memory_squeeze, no_room_opens_at_any_later_reading_whatever_the_drivers_budget_does)
{ av::VramLedger         ledger;
  av::MovingBudgetSource driver;
  driver.budget = 2 * gib;
  driver.usage = gib;
  ledger.learn(card);
  static_cast<void>(ledger.follow(&driver));
  CHECK(ledger.take(0u));
  {
      const av::MemorySqueeze squeeze(ledger);
      const std::uint64_t budgets[3] = {2 * gib, gib + 256 * mib, 10 * card};
      for (const std::uint64_t budget : budgets) {
          driver.budget = budget;
          ledger.reserve_vram(0u);
          CHECK(!ledger.take(1u));
          CHECK_EQ(ledger.free_bytes(), 0u);
      }
      driver.usage = driver.budget + gib;
      ledger.reserve_vram(0u);
      CHECK(!ledger.take(1u));
      CHECK_EQ(ledger.free_bytes(), 0u);
  }
  CHECK_EQ(ledger.used(), 0u);
  driver.usage = driver.budget - gib;
  CHECK(ledger.take(0u));
  CHECK_EQ(ledger.free_bytes(), gib); }

TEST(memory_squeeze, memory_the_code_under_test_gives_back_is_free_again_at_once_and_no_more)
{ av::VramLedger         ledger;
  av::MovingBudgetSource driver;
  driver.budget = 2 * gib;
  driver.usage = gib;
  ledger.learn(card);
  static_cast<void>(ledger.follow(&driver));
  CHECK(ledger.take(64 * mib));
  {
      const av::MemorySqueeze squeeze(ledger);
      ledger.give(64 * mib);
      driver.budget = gib;
      ledger.reserve_vram(0u);
      CHECK(ledger.take(64 * mib));
      CHECK(!ledger.take(1u));
      ledger.give(64 * mib);
  }
  CHECK_EQ(ledger.used(), 0u); }

TEST(memory_squeeze, a_squeeze_of_a_gpu_that_shares_host_memory_refuses_every_take_and_gives_both_ledgers_back)
{ av::HostRamLedger      host;
  av::VramLedger         ledger;
  av::MovingBudgetSource driver;
  driver.budget = 2 * gib;
  driver.usage = gib;
  host.budget(card);
  CHECK(host.take(card - gib / 2u));
  ledger.learn(card);
  ledger.share_host_ram(&host);
  static_cast<void>(ledger.follow(&driver));
  CHECK(ledger.take(0u));
  {
      const av::MemorySqueeze squeeze(ledger, host);
      driver.budget = 10 * card;
      ledger.reserve_vram(0u);
      CHECK(!ledger.take(1u));
      host.give(gib / 4u);
      CHECK(!ledger.take(1u));
  }
  CHECK_EQ(host.budget(), card);
  CHECK_EQ(host.used(), card - gib / 2u - gib / 4u);
  CHECK_EQ(ledger.used(), 0u); }

TEST(memory_squeeze, a_squeeze_of_a_gpu_that_shares_host_memory_leaves_no_room_when_the_host_floor_lets_more_through)
{ av::FakeMemoryGauge gauge;
  gauge.free_bytes = 6 * gib;
  av::HostRamLedger host;
  host.budget(card);
  host.watch(&gauge);
  host.floor(4 * gib);
  av::VramLedger ledger;
  ledger.learn(card);
  ledger.share_host_ram(&host);
  CHECK(ledger.take(64 * mib));
  CHECK(ledger.admissible() < ledger.free_bytes());
  {
      const av::MemorySqueeze squeeze(ledger);
      CHECK(!ledger.take(1u));
      gauge.set(12 * gib, av::HostRamLedger::refresh_ms);
      CHECK(!ledger.take(1u));
      host.floor(2 * gib);
      CHECK(!ledger.take(1u));
      CHECK_EQ(ledger.free_bytes(), 0u);
      ledger.give(64 * mib);
      CHECK(ledger.take(64 * mib));
      CHECK(!ledger.take(1u));
  }
  CHECK_EQ(ledger.used(), 64 * mib);
  CHECK_EQ(host.used(), 64 * mib);
  ledger.give(64 * mib);
  CHECK(ledger.take(gib));
  ledger.give(gib);
  CHECK_EQ(host.used(), 0u); }

TEST(memory_squeeze, a_squeeze_of_a_gpu_that_shares_host_memory_leaves_no_room_when_memory_is_given_back_to_the_host)
{ av::HostRamLedger host;
  host.budget(card);
  CHECK(host.take(card - gib / 2u));
  av::VramLedger ledger;
  ledger.learn(card);
  ledger.share_host_ram(&host);
  CHECK(ledger.admissible() < ledger.free_bytes());
  {
      const av::MemorySqueeze squeeze(ledger);
      CHECK(!ledger.take(1u));
      host.give(gib / 4u);
      CHECK(!ledger.take(1u));
      CHECK_EQ(ledger.free_bytes(), 0u);
  }
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(host.used(), card - gib / 2u - gib / 4u); }
