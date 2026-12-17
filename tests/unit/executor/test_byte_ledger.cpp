#include "executor/byte_ledger.hpp"
#include "executor/host_ram_ledger.hpp"
#include "executor/ledger_relief.hpp"
#include "executor/vram_account.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::ByteLedger;
using av::HostRamLedger;
using av::VramLedger;

namespace {

constexpr std::uint64_t gib = 1ull << 30;

class GivingRelief final : public av::LedgerRelief {
public:
    GivingRelief(ByteLedger &held, std::uint64_t bytes) : held_(held), bytes_(bytes), asked_(0u), ledger_(nullptr), taker_(nullptr) {}

    void relieve(const ByteLedger &ledger, const av::VramAccount *taker) override
    { asked_++;
      ledger_ = &ledger;
      taker_ = taker;
      held_.give(bytes_); }

    std::uint32_t asked() const { return asked_; }
    const ByteLedger *ledger() const { return ledger_; }
    const av::VramAccount *taker() const { return taker_; }

private:
    ByteLedger             &held_;
    std::uint64_t           bytes_;
    std::uint32_t           asked_;
    const ByteLedger       *ledger_;
    const av::VramAccount  *taker_;
};

}

TEST(byte_ledger, a_new_ledger_has_no_cap_and_nothing_used)
{ HostRamLedger ledger;
  const ByteLedger &base = ledger;
  CHECK_EQ(base.cap(), UINT64_MAX);
  CHECK_EQ(base.used(), 0u);
  CHECK_EQ(base.refusals(), 0u);
  CHECK_EQ(base.free_bytes(), UINT64_MAX); }

TEST(byte_ledger, both_kinds_of_ledger_count_through_the_one_lock_free_take_and_give)
{ HostRamLedger host;
  VramLedger    vram;
  host.budget(4 * gib);
  vram.learn(16 * gib);
  ByteLedger &first = host;
  ByteLedger &second = vram;
  CHECK(first.take(4 * gib));
  CHECK(!first.take(1u));
  CHECK(second.take(14 * gib));
  CHECK(!second.take(1u));
  first.give(gib);
  second.give(gib);
  CHECK_EQ(host.used(), 3 * gib);
  CHECK_EQ(vram.used(), 13 * gib);
  CHECK_EQ(first.free_bytes(), gib);
  CHECK_EQ(second.free_bytes(), gib); }

TEST(byte_ledger, a_refusal_is_counted_once_and_changes_nothing)
{ HostRamLedger ledger;
  ledger.budget(10u);
  ByteLedger &base = ledger;
  CHECK(base.take(10u));
  CHECK(!base.take(1u));
  CHECK(!base.take(UINT64_MAX));
  CHECK_EQ(base.refusals(), 2u);
  CHECK_EQ(base.used(), 10u); }

TEST(byte_ledger, a_cap_lowered_below_what_is_used_refuses_everything_until_enough_is_given)
{ HostRamLedger ledger;
  ledger.budget(100u);
  ByteLedger &base = ledger;
  CHECK(base.take(80u));
  ledger.budget(50u);
  CHECK(!base.take(1u));
  CHECK_EQ(base.free_bytes(), 0u);
  base.give(40u);
  CHECK(base.take(10u)); }

TEST(byte_ledger, a_new_ledger_has_no_relief_and_relieve_by_installs_or_clears_one)
{ VramLedger ledger;
  GivingRelief relief(ledger, 0u);
  CHECK(ledger.relief() == nullptr);
  ledger.relieve_by(&relief);
  CHECK(ledger.relief() == &relief);
  ledger.relieve_by(nullptr);
  CHECK(ledger.relief() == nullptr); }

TEST(byte_ledger, a_take_refused_on_a_relieved_ledger_asks_the_relief_once_and_is_retried)
{ HostRamLedger ledger;
  ledger.budget(10 * gib);
  CHECK(ledger.take(8 * gib));
  GivingRelief relief(ledger, 4 * gib);
  ledger.relieve_by(&relief);
  av::VramAccount account(ledger);
  CHECK(account.take(5 * gib));
  CHECK_EQ(relief.asked(), 1u);
  CHECK(relief.ledger() == &ledger);
  CHECK(relief.taker() == &account);
  CHECK_EQ(ledger.used(), 9 * gib);
  CHECK(account.take(gib));
  CHECK_EQ(relief.asked(), 1u); }

TEST(byte_ledger, a_relief_that_frees_too_little_leaves_the_take_refused_and_without_a_relief_nobody_is_asked)
{ HostRamLedger ledger;
  ledger.budget(10 * gib);
  CHECK(ledger.take(8 * gib));
  GivingRelief relief(ledger, gib);
  av::VramAccount account(ledger);
  CHECK(!account.take(4 * gib));
  CHECK_EQ(relief.asked(), 0u);
  ledger.relieve_by(&relief);
  CHECK(!account.take(4 * gib));
  CHECK_EQ(relief.asked(), 1u);
  CHECK_EQ(ledger.used(), 7 * gib);
  CHECK_EQ(account.held(), 0u); }

TEST(byte_ledger, reserved_room_is_used_like_any_and_only_what_is_spent_of_it_is_charged)
{ HostRamLedger ledger;
  ledger.budget(8 * gib);
  CHECK(ledger.reserve(3 * gib));
  CHECK_EQ(ledger.used(), 3 * gib);
  CHECK_EQ(ledger.reserved(), 3 * gib);
  CHECK_EQ(ledger.charged(), 0u);
  CHECK(ledger.take(gib));
  CHECK_EQ(ledger.charged(), gib);
  ledger.spend_reserved(2 * gib);
  CHECK_EQ(ledger.reserved(), gib);
  CHECK_EQ(ledger.charged(), 3 * gib);
  ledger.refill_reserved(gib);
  CHECK_EQ(ledger.reserved(), 2 * gib);
  ledger.release(2 * gib);
  CHECK_EQ(ledger.used(), 2 * gib);
  CHECK_EQ(ledger.reserved(), 0u);
  CHECK_EQ(ledger.charged(), 2 * gib); }

TEST(byte_ledger, a_refused_reservation_reserves_nothing_and_is_counted)
{ HostRamLedger ledger;
  ledger.budget(2 * gib);
  CHECK(!ledger.reserve(3 * gib));
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(ledger.reserved(), 0u);
  CHECK_EQ(ledger.refusals(), 1u); }

TEST(byte_ledger, the_reserved_count_neither_wraps_below_zero_nor_past_the_top_and_charged_never_goes_negative)
{ HostRamLedger ledger;
  CHECK(ledger.reserve(gib));
  ledger.spend_reserved(2 * gib);
  CHECK_EQ(ledger.reserved(), 0u);
  ledger.release(gib);
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(ledger.reserved(), 0u);
  ledger.refill_reserved(gib);
  CHECK_EQ(ledger.charged(), 0u);
  ledger.refill_reserved(UINT64_MAX);
  CHECK_EQ(ledger.reserved(), UINT64_MAX); }

TEST(byte_ledger_passing, passed_bytes_stay_used_and_cover_the_next_take_unjudged)
{ HostRamLedger ledger;
  ledger.budget(4 * gib);
  CHECK(ledger.reserve(3 * gib));
  ledger.pass(3 * gib);
  CHECK_EQ(ledger.used(), 3 * gib);
  CHECK_EQ(ledger.reserved(), 0u);
  CHECK_EQ(ledger.passing(), 3 * gib);
  CHECK(ledger.take(2 * gib));
  CHECK_EQ(ledger.used(), 3 * gib);
  CHECK_EQ(ledger.passing(), gib);
  CHECK(ledger.take_session(gib / 2u));
  CHECK_EQ(ledger.used(), 3 * gib);
  CHECK_EQ(ledger.passing(), gib / 2u);
  ledger.recall(3 * gib);
  CHECK_EQ(ledger.passing(), 0u);
  CHECK_EQ(ledger.used(), 3 * gib - gib / 2u);
  ledger.recall(gib);
  CHECK_EQ(ledger.used(), 3 * gib - gib / 2u); }

TEST(byte_ledger_passing, a_take_refused_past_what_passes_leaves_the_passing_bytes)
{ HostRamLedger ledger;
  ledger.budget(2 * gib);
  CHECK(ledger.reserve(gib));
  ledger.pass(gib);
  CHECK(!ledger.take(3 * gib));
  CHECK(!ledger.take_session(3 * gib));
  CHECK_EQ(ledger.passing(), gib);
  CHECK_EQ(ledger.used(), gib);
  CHECK(ledger.take(2 * gib));
  CHECK_EQ(ledger.passing(), 0u);
  CHECK_EQ(ledger.used(), 2 * gib); }

TEST(byte_ledger_passing, video_memory_that_passes_is_not_judged_again_by_the_cap_or_the_host)
{ HostRamLedger host;
  host.budget(2 * gib);
  VramLedger vram;
  vram.share_host_ram(&host);
  vram.learn(64 * gib);
  CHECK(vram.reserve(gib));
  vram.pass(gib);
  CHECK(host.take(gib));
  CHECK(vram.take(gib));
  CHECK_EQ(vram.used(), gib);
  CHECK_EQ(host.used(), 2 * gib);
  CHECK(vram.reserve(0u));
  vram.give(gib);
  host.give(gib);
  CHECK(vram.reserve(gib));
  vram.pass(gib);
  CHECK(host.take(gib));
  CHECK(!vram.take(2 * gib));
  CHECK(!vram.take_session(2 * gib));
  CHECK_EQ(vram.passing(), gib);
  CHECK(vram.take_session(gib));
  CHECK_EQ(vram.passing(), 0u);
  CHECK_EQ(vram.used(), gib); }

TEST(byte_ledger_passing, what_the_hosts_layout_adds_to_a_leased_object_is_counted_and_not_judged)
{ constexpr std::uint64_t mib = std::uint64_t{1} << 20u;
  HostRamLedger ledger;
  ledger.budget(16 * mib);
  CHECK(ledger.reserve(16 * mib));
  ledger.pass(16 * mib);
  CHECK(!ledger.take(18 * mib + 1u));
  CHECK_EQ(ledger.passing(), 16 * mib);
  CHECK(ledger.take(18 * mib));
  CHECK_EQ(ledger.used(), 18 * mib);
  CHECK(!ledger.take(1u));
  ledger.give(17 * mib);
  CHECK(ledger.reserve(15 * mib));
  ledger.pass(mib);
  CHECK(!ledger.take(2 * mib + 1u));
  CHECK(ledger.take(2 * mib));
  CHECK_EQ(ledger.used(), 17 * mib);
  CHECK_EQ(ledger.passing(), 0u); }

TEST(byte_ledger_passing, the_layout_excess_of_leased_video_memory_is_counted_on_the_gpu_and_the_host)
{ constexpr std::uint64_t mib = std::uint64_t{1} << 20u;
  HostRamLedger host;
  host.budget(2 * gib);
  VramLedger vram;
  vram.share_host_ram(&host);
  vram.learn(64 * gib);
  const std::uint64_t cap = vram.cap();
  CHECK(vram.reserve(cap));
  vram.pass(4 * mib);
  CHECK(!vram.take(5 * mib + 1u));
  CHECK(!vram.take_session(5 * mib));
  CHECK_EQ(vram.passing(), 4 * mib);
  CHECK_EQ(vram.used(), cap);
  CHECK(vram.take(5 * mib));
  CHECK_EQ(vram.passing(), 0u);
  CHECK_EQ(vram.used(), cap + mib);
  CHECK_EQ(host.used(), cap + mib);
  CHECK_EQ(host.video(), cap + mib);
  CHECK(!vram.take(1u));
  vram.give(5 * mib);
  CHECK_EQ(vram.used(), cap - 4 * mib);
  CHECK_EQ(host.used(), cap - 4 * mib); }
