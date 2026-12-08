#include "executor/vram_ledger.hpp"
#include "harness/executor/lease_rig.hpp"
#include "harness/executor/memory_squeeze.hpp"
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

TEST(lease_rig, the_room_stays_what_was_asked_for_whatever_the_drivers_budget_does_while_the_driver_has_that_much_free)
{
    av::VramLedger         ledger;
    av::MovingBudgetSource source;
    source.budget = 2 * gib;
    source.usage = gib;
    ledger.learn(card);
    ledger.follow(&source);
    CHECK(ledger.take(0u));
    {
        av::LeaseRig lease(&ledger, nullptr, room, nothing);
        CHECK_EQ(lease.room(), room);
        CHECK_EQ(lease.in_use(), 0u);
        ledger.reserve_vram(0u);
        CHECK(ledger.take(0u));
        CHECK_EQ(lease.room(), room);
        source.budget = source.usage + 2u * room;
        ledger.reserve_vram(0u);
        CHECK(ledger.take(0u));
        CHECK_EQ(lease.room(), room);
        source.budget = 10 * card;
        ledger.reserve_vram(0u);
        CHECK(ledger.take(0u));
        CHECK_EQ(lease.room(), room);
        CHECK_EQ(lease.in_use(), 0u);
        CHECK(lease.admit(room));
        CHECK(!lease.admit(1u));
    }
    CHECK_EQ(ledger.used(), 0u);
    source.budget = source.usage + gib;
    CHECK(ledger.take(0u));
    CHECK_EQ(ledger.free_bytes(), gib);
}

TEST(lease_rig, a_squeeze_inside_a_lease_rig_leaves_no_room_and_gives_the_rig_its_room_back)
{
    av::VramLedger         ledger;
    av::MovingBudgetSource source;
    source.budget = 2 * gib;
    source.usage = gib;
    ledger.learn(card);
    ledger.follow(&source);
    CHECK(ledger.take(room));
    const std::uint64_t start = ledger.used();
    {
        av::LeaseRig lease(&ledger, nullptr, room, nothing);
        {
            const av::MemorySqueeze squeeze(ledger);
            ledger.reserve_vram(0u);
            CHECK(!ledger.take(1u));
            CHECK_EQ(lease.room(), 0u);
        }
        CHECK(ledger.take(0u));
        CHECK_EQ(lease.room(), room);
        CHECK(lease.admit(room));
        CHECK(!lease.admit(1u));
    }
    CHECK_EQ(ledger.used(), start);
}
