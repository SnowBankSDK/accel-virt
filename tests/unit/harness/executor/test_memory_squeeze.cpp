#include "executor/host_ram_ledger.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/memory_squeeze.hpp"
#include "harness/executor/moving_budget_source.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

namespace {

constexpr std::uint64_t mib = 1ull << 20;
constexpr std::uint64_t gib = 1ull << 30;
constexpr std::uint64_t card = 16 * gib;

}

TEST(memory_squeeze, a_budget_that_drops_between_the_read_and_the_take_still_leaves_no_room)
{
    av::VramLedger         ledger;
    av::MovingBudgetSource source;
    source.budget = card;
    ledger.learn(card);
    ledger.follow(&source);
    CHECK(ledger.take(0u));
    source.budget = gib;
    ledger.reserve_vram(0u);
    {
        const av::MemorySqueeze squeeze(ledger);
        CHECK(!ledger.take(1u));
        CHECK_EQ(ledger.free_bytes(), 0u);
    }
    CHECK_EQ(ledger.used(), 0u);
    CHECK(ledger.take(0u));
    CHECK_EQ(ledger.free_bytes(), gib);
}

TEST(memory_squeeze, no_room_opens_at_any_later_refresh_whatever_the_drivers_budget_does)
{
    av::VramLedger         ledger;
    av::MovingBudgetSource source;
    source.budget = 2 * gib;
    source.usage = gib;
    ledger.learn(card);
    ledger.follow(&source);
    CHECK(ledger.take(0u));
    {
        const av::MemorySqueeze squeeze(ledger);
        ledger.reserve_vram(0u);
        CHECK(!ledger.take(1u));
        CHECK_EQ(ledger.free_bytes(), 0u);
        source.budget = gib + 256 * mib;
        ledger.reserve_vram(0u);
        CHECK(!ledger.take(1u));
        CHECK_EQ(ledger.free_bytes(), 0u);
        source.budget = 10 * card;
        ledger.reserve_vram(0u);
        CHECK(!ledger.take(1u));
        CHECK_EQ(ledger.free_bytes(), 0u);
        source.usage = source.budget + gib;
        ledger.reserve_vram(0u);
        CHECK(!ledger.take(1u));
        CHECK_EQ(ledger.free_bytes(), 0u);
    }
    CHECK_EQ(ledger.used(), 0u);
    source.usage = source.budget - gib;
    CHECK(ledger.take(0u));
    CHECK_EQ(ledger.free_bytes(), gib);
}

TEST(memory_squeeze, memory_the_code_under_test_gives_back_is_free_again_at_once_and_no_more)
{
    av::VramLedger         ledger;
    av::MovingBudgetSource source;
    source.budget = 2 * gib;
    source.usage = gib;
    ledger.learn(card);
    ledger.follow(&source);
    CHECK(ledger.take(64 * mib));
    source.usage += 64 * mib;
    {
        const av::MemorySqueeze squeeze(ledger);
        ledger.give(64 * mib);
        source.usage -= 64 * mib;
        CHECK(ledger.take(64 * mib));
        CHECK(!ledger.take(1u));
        ledger.give(64 * mib);
    }
    CHECK_EQ(ledger.used(), 0u);
    CHECK(ledger.take(0u));
    CHECK_EQ(ledger.free_bytes(), gib);
}

TEST(memory_squeeze, a_squeeze_of_a_gpu_that_shares_host_memory_is_full_where_the_host_has_less_room_and_gives_both_back)
{
    av::HostRamLedger      host;
    av::VramLedger         ledger;
    av::MovingBudgetSource source;
    host.budget(card);
    CHECK(host.take(card - gib / 2u));
    source.budget = 2 * gib;
    source.usage = gib;
    ledger.learn(card);
    ledger.share_host_ram(&host);
    ledger.follow(&source);
    CHECK(ledger.take(0u));
    {
        const av::MemorySqueeze squeeze(ledger, host);
        ledger.reserve_vram(0u);
        CHECK(!ledger.take(1u));
        CHECK_EQ(ledger.free_bytes(), 0u);
    }
    CHECK_EQ(host.budget(), card);
    CHECK_EQ(host.used(), card - gib / 2u);
    CHECK_EQ(ledger.used(), 0u);
}
