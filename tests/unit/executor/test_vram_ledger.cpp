#include "executor/host_ram_ledger.hpp"
#include "executor/vram_account.hpp"
#include "executor/vram_budget_source.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/fake_memory_gauge.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/context/host_ram_policy.hpp"
#include "proto/context/vram_policy.hpp"

#include <cstdint>
#include <thread>

using av::VramLedger;

namespace {

constexpr std::uint64_t gib = 1ull << 30;


class FixedSource final : public av::VramBudgetSource {
public:
    FixedSource(std::uint64_t budget, std::uint64_t usage) : budget_(budget), usage_(usage) {}
    bool device_local(std::uint64_t &budget, std::uint64_t &usage) override
    { budget = budget_;
      usage = usage_;
      return true; }

private:
    std::uint64_t budget_;
    std::uint64_t usage_;
};

// A driver whose budget stays and whose usage grows with what is allocated in it.
class AllocatingSource final : public av::VramBudgetSource {
public:
    AllocatingSource(std::uint64_t budget) : budget_(budget), usage_(0u), reads_(0u) {}
    bool device_local(std::uint64_t &budget, std::uint64_t &usage) override
    { reads_++;
      budget = budget_;
      usage = usage_;
      return true; }
    void          allocate(std::uint64_t bytes) { usage_ += bytes; }
    std::uint32_t reads() const { return reads_; }

private:
    std::uint64_t budget_;
    std::uint64_t usage_;
    std::uint32_t reads_;
};

}

TEST(vram_ledger, a_ledger_that_has_learnt_no_card_answers_to_nobody)
{ VramLedger ledger;
  CHECK(ledger.take(100 * gib));
  CHECK_EQ(ledger.used(), 100 * gib);
  CHECK_EQ(ledger.refusals(), 0u);
  CHECK(ledger.invariants_hold()); }

TEST(vram_ledger, the_cap_is_the_policys_cap_of_the_card_and_follows_the_reserve)
{ VramLedger ledger;
  ledger.learn(16 * gib);
  CHECK_EQ(ledger.total(), 16 * gib);
  CHECK_EQ(ledger.cap(), 14 * gib);
  ledger.reserve_vram(4096u);
  CHECK_EQ(ledger.cap(), 12 * gib);
  CHECK(ledger.invariants_hold()); }

TEST(vram_ledger, a_take_that_would_pass_the_cap_is_refused_and_changes_nothing)
{ VramLedger ledger;
  ledger.learn(16 * gib);
  CHECK(ledger.take(10 * gib));
  CHECK(!ledger.take(5 * gib));
  CHECK_EQ(ledger.used(), 10 * gib);
  CHECK_EQ(ledger.refusals(), 1u);
  CHECK_EQ(ledger.free_bytes(), 4 * gib); }

TEST(vram_ledger, the_cap_itself_fits_and_one_byte_more_does_not)
{ VramLedger ledger;
  ledger.learn(16 * gib);
  CHECK(ledger.take(14 * gib));
  CHECK_EQ(ledger.free_bytes(), 0u);
  CHECK(!ledger.take(1u));
  ledger.give(14 * gib);
  CHECK(!ledger.take(14 * gib + 1u));
  CHECK(ledger.take(14 * gib)); }

TEST(vram_ledger, a_huge_take_cannot_wrap_the_sum_past_the_cap)
{ VramLedger ledger;
  ledger.learn(16 * gib);
  CHECK(ledger.take(1u));
  CHECK(!ledger.take(UINT64_MAX));
  CHECK(!ledger.take(UINT64_MAX - 1u));
  CHECK_EQ(ledger.used(), 1u); }

TEST(vram_ledger, giving_back_more_than_is_held_leaves_zero_not_a_wrapped_count)
{ VramLedger ledger;
  ledger.learn(16 * gib);
  CHECK(ledger.take(gib));
  ledger.give(5 * gib);
  CHECK_EQ(ledger.used(), 0u); }

TEST(vram_ledger, lowering_the_cap_below_what_is_held_refuses_new_takes_and_keeps_the_old)
{ VramLedger ledger;
  ledger.learn(16 * gib);
  CHECK(ledger.take(13 * gib));
  ledger.reserve_vram(8192u);
  CHECK_EQ(ledger.cap(), 8 * gib);
  CHECK(!ledger.take(1u));
  CHECK_EQ(ledger.used(), 13 * gib);
  CHECK_EQ(ledger.free_bytes(), 0u); }

TEST(vram_ledger, racing_threads_never_hold_more_than_the_cap_and_end_at_zero)
{ VramLedger ledger;
  ledger.learn(2 * gib);
  const std::uint64_t cap = ledger.cap();
  std::uint64_t       over = 0u;
  auto work = [&] {
      for (std::uint32_t i = 0u; i < 20000u; i++) {
          if (!ledger.take(cap / 3u)) continue;
          if (ledger.used() > cap) __atomic_add_fetch(&over, 1u, __ATOMIC_RELAXED);
          ledger.give(cap / 3u);
      }
  };
  std::thread a(work), b(work), c(work), d(work);
  a.join(); b.join(); c.join(); d.join();
  CHECK_EQ(over, 0u);
  CHECK_EQ(ledger.used(), 0u); }

TEST(vram_ledger, the_advertised_cap_stays_the_policys_while_the_followed_cap_falls_with_the_host)
{ VramLedger  ledger;
  FixedSource source(6 * gib, 5 * gib);
  ledger.learn(16 * gib);
  ledger.follow(&source);
  CHECK(ledger.take(1));
  CHECK(ledger.cap() < ledger.advertised());
  CHECK_EQ(ledger.advertised(), 14 * gib);
  ledger.reserve_vram(4096u);
  CHECK_EQ(ledger.advertised(), 12 * gib); }

TEST(vram_ledger, the_followed_cap_keeps_the_ledgers_own_memory_when_the_hosts_usage_does_not_count_it)
{ VramLedger  ledger;
  FixedSource source(gib, 0u);
  ledger.learn(16 * gib);
  ledger.follow(&source);
  CHECK(ledger.take(768ull << 20));
  ledger.reserve_vram(0u);
  CHECK(ledger.take(512ull << 20));
  CHECK_EQ(ledger.cap(), gib + (768ull << 20));
  CHECK(!ledger.take(gib + (1ull << 20))); }

TEST(vram_ledger, the_ledger_keeps_the_budget_and_usage_its_driver_last_reported)
{ VramLedger ledger;
  ledger.learn(8 * gib);
  FixedSource driver(6 * gib, 2 * gib);
  CHECK(ledger.follow(&driver) == nullptr);
  CHECK_EQ(ledger.driver_budget(), 0u);
  CHECK_EQ(ledger.driver_usage(), 0u);
  CHECK(ledger.take(gib));
  CHECK_EQ(ledger.driver_budget(), 6 * gib);
  CHECK_EQ(ledger.driver_usage(), 2 * gib);
  CHECK_EQ(ledger.cap(), 4 * gib); }

TEST(vram_ledger_uma, a_uma_gpus_take_is_refused_by_the_host_ram_floor)
{ av::HostRamLedger   host;
  av::FakeMemoryGauge gauge;
  gauge.free_bytes = 10 * gib;
  host.watch(&gauge);
  host.floor(4 * gib);
  VramLedger ledger;
  ledger.learn(16 * gib);
  ledger.share_host_ram(&host);
  CHECK(!ledger.take(7 * gib));
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(host.used(), 0u);
  CHECK(ledger.take(5 * gib));
  CHECK_EQ(host.used(), 5 * gib);
  CHECK_EQ(ledger.admissible(), gib - av::HostRamPolicy::staging_share);
  ledger.give(5 * gib);
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(host.used(), 0u);
  CHECK(ledger.take_session(6 * gib));
  CHECK_EQ(host.used(), 6 * gib); }

TEST(vram_ledger_uma, a_uma_gpu_advertises_no_more_than_the_host_ram_budget)
{ av::HostRamLedger host;
  host.budget(3 * gib);
  VramLedger ledger;
  ledger.learn(16 * gib);
  CHECK_EQ(ledger.advertised(), 14 * gib);
  ledger.share_host_ram(&host);
  CHECK(ledger.shares_host_ram());
  CHECK_EQ(ledger.advertised(), 3 * gib - av::HostRamPolicy::staging_share);
  CHECK_EQ(ledger.cap(), 3 * gib - av::HostRamPolicy::staging_share);
  CHECK(!ledger.take(3 * gib + 1u));
  host.budget(0u);
  ledger.reserve_vram(0u);
  CHECK_EQ(ledger.advertised(), 14 * gib);
  CHECK(ledger.invariants_hold()); }

TEST(vram_ledger_uma, a_uma_gpu_is_bounded_by_the_host_ram_ledger_and_not_by_its_drivers_budget)
{ av::HostRamLedger   host;
  av::FakeMemoryGauge gauge;
  gauge.free_bytes = 10 * gib;
  host.watch(&gauge);
  host.floor(gib);
  VramLedger ledger;
  ledger.learn(16 * gib);
  ledger.share_host_ram(&host);
  AllocatingSource driver(gib);
  driver.allocate(gib);
  CHECK(ledger.follow(&driver) == nullptr);
  CHECK(ledger.take(4 * gib));
  ledger.give(4 * gib);
  CHECK(ledger.take(4 * gib));
  CHECK_EQ(driver.reads(), 0u);
  CHECK_EQ(ledger.cap(), 14 * gib);
  CHECK(!ledger.take(6 * gib));
  CHECK_EQ(host.tight_refusals(), 1u);
  CHECK(ledger.invariants_hold()); }

TEST(vram_ledger_uma, a_host_ram_refusal_gives_the_video_memory_back)
{ av::HostRamLedger host;
  host.budget(2 * gib);
  VramLedger ledger;
  ledger.learn(16 * gib);
  ledger.share_host_ram(&host);
  ledger.reserve_vram(0u);
  av::VramAccount other(host);
  CHECK(other.take(2 * gib));
  CHECK(!ledger.take(gib));
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(host.used(), 2 * gib); }

TEST(vram_ledger, the_room_a_reservation_holds_idle_is_not_admitted_again_when_the_driver_counts_it_free)
{ VramLedger       ledger;
  AllocatingSource driver(4 * gib);
  ledger.learn(16 * gib);
  static_cast<void>(ledger.follow(&driver));
  CHECK(ledger.reserve(3 * gib));
  CHECK_EQ(ledger.cap(), 4 * gib);
  ledger.reserve_vram(0u);
  CHECK(!ledger.take(2 * gib));
  CHECK_EQ(ledger.cap(), 4 * gib);
  CHECK(ledger.take(gib));
  CHECK_EQ(driver.reads(), 2u);
  CHECK(ledger.invariants_hold()); }

TEST(vram_ledger, room_a_reservation_spends_on_an_allocation_counts_as_the_drivers_and_leaves_the_room_as_it_was)
{ VramLedger       ledger;
  AllocatingSource driver(4 * gib);
  ledger.learn(16 * gib);
  static_cast<void>(ledger.follow(&driver));
  CHECK(ledger.reserve(3 * gib));
  ledger.spend_reserved(gib);
  driver.allocate(gib);
  ledger.reserve_vram(0u);
  CHECK(!ledger.take(gib + 1u));
  CHECK_EQ(ledger.cap(), 4 * gib);
  CHECK(ledger.take(gib));
  CHECK_EQ(ledger.free_bytes(), 0u);
  CHECK(ledger.invariants_hold()); }

TEST(vram_ledger, a_ledger_told_to_follow_no_source_caps_at_the_policy_and_is_handed_the_source_it_followed)
{ VramLedger       ledger;
  AllocatingSource driver(4 * gib);
  ledger.learn(16 * gib);
  CHECK(ledger.follow(&driver) == nullptr);
  CHECK(ledger.take(gib));
  CHECK_EQ(ledger.cap(), 4 * gib);
  CHECK(ledger.follow(nullptr) == &driver);
  CHECK_EQ(ledger.cap(), 14 * gib);
  CHECK(ledger.take(8 * gib));
  CHECK_EQ(driver.reads(), 1u);
  CHECK(ledger.invariants_hold());
  CHECK(ledger.follow(&driver) == nullptr);
  CHECK(ledger.take(1u));
  CHECK_EQ(driver.reads(), 2u);
  CHECK_EQ(ledger.cap(), 13 * gib); }

TEST(vram_ledger, reserved_room_past_what_is_used_breaks_the_invariant)
{ VramLedger ledger;
  ledger.learn(16 * gib);
  CHECK(ledger.invariants_hold());
  ledger.refill_reserved(gib);
  CHECK(!ledger.invariants_hold()); }

// Evicted bytes cost no video memory, and cost the host's RAM only what no longer fits beside what is in use.
TEST(vram_ledger, evicted_bytes_cost_the_host_only_what_exceeds_the_video_memory)
{
    av::VramLedger    ledger;
    av::HostRamLedger host;
    ledger.learn(1024ull << 20u);
    ledger.spill_to(&host);
    const std::uint64_t cap = ledger.cap();
    const std::uint64_t half = cap / 2u;
    const std::uint64_t before = host.used();
    CHECK(ledger.take(half));
    ledger.give(half);
    ledger.paged_out(half);
    CHECK_EQ(ledger.used(), 0u);
    CHECK_EQ(ledger.paged(), half);
    CHECK_EQ(ledger.spilled(), 0u);
    CHECK_EQ(host.used(), before);
    CHECK(ledger.take(cap - half));
    CHECK_EQ(ledger.spilled(), 0u);
    ledger.give(cap - half);
    CHECK(ledger.take(cap));
    CHECK_EQ(ledger.spilled(), half);
    CHECK_EQ(host.used(), before + half);
    ledger.give(cap);
    CHECK_EQ(ledger.spilled(), 0u);
    CHECK_EQ(host.used(), before);
    ledger.paged_back(half);
    CHECK_EQ(ledger.paged(), 0u);
    CHECK(ledger.invariants_hold());
}

TEST(vram_ledger, evicted_bytes_of_video_memory_that_is_the_hosts_ram_cost_the_host_what_its_swap_has_no_room_for)
{
    av::VramLedger      ledger;
    av::HostRamLedger   host;
    av::FakeMemoryGauge gauge;
    host.watch(&gauge);
    ledger.learn(1024ull << 20u);
    ledger.share_host_ram(&host);
    const std::uint64_t cap = ledger.cap();
    const std::uint64_t half = cap / 2u;
    const std::uint64_t before = host.used();
    CHECK(ledger.take(half));
    CHECK_EQ(host.used(), before + half);
    ledger.give(half);
    ledger.paged_out(half);
    CHECK_EQ(ledger.used(), 0u);
    CHECK_EQ(ledger.paged(), half);
    CHECK_EQ(ledger.spilled(), half);
    CHECK_EQ(host.used(), before + half);
    ledger.paged_back(half);
    CHECK_EQ(host.used(), before);

    gauge.swap_bytes = half;
    ledger.paged_out(half);
    CHECK_EQ(ledger.spilled(), half - half / 2u);
    CHECK_EQ(host.used(), before + half - half / 2u);
    gauge.swap_bytes = 4u * cap;
    CHECK(ledger.take(cap));
    CHECK_EQ(ledger.spilled(), 0u);
    CHECK_EQ(host.used(), before + cap);
    ledger.give(cap);
    ledger.paged_back(half);
    CHECK_EQ(ledger.paged(), 0u);
    CHECK_EQ(ledger.spilled(), 0u);
    CHECK_EQ(host.used(), before);
    CHECK(ledger.invariants_hold());
}

TEST(vram_ledger, video_memory_that_is_the_hosts_ram_is_capped_at_what_the_guest_was_told)
{
    av::VramLedger    ledger;
    av::HostRamLedger host;
    host.budget(8ull << 30u);
    ledger.learn(12ull << 30u);
    ledger.share_host_ram(&host);
    const std::uint64_t policy = ledger.cap();
    ledger.tell(2ull << 30u);
    CHECK_EQ(ledger.cap(), 2ull << 30u);
    CHECK_EQ(ledger.advertised(), 2ull << 30u);
    ledger.tell(64ull << 30u);
    CHECK_EQ(ledger.cap(), policy);
    ledger.tell(0u);
    CHECK_EQ(ledger.cap(), policy);
    av::VramLedger discrete;
    discrete.learn(8ull << 30u);
    const std::uint64_t own = discrete.cap();
    discrete.tell(1ull << 30u);
    CHECK_EQ(discrete.cap(), own);
}

// A base ledger keeps no count of evicted bytes.
TEST(byte_ledger, a_ledger_that_is_not_video_memory_ignores_paging)
{
    av::HostRamLedger ledger;
    ledger.paged_out(4096u);
    ledger.paged_back(4096u);
    CHECK_EQ(ledger.used(), 0u);
}
