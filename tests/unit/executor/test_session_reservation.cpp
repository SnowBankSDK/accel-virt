#include "executor/byte_ledger.hpp"
#include "executor/host_ram_ledger.hpp"
#include "executor/session_reservation.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::SessionReservation;

namespace {

constexpr std::uint64_t mib = std::uint64_t{1} << 20u;

class ClosingLedger final : public av::ByteLedger {
public:
    explicit ClosingLedger(std::uint64_t cap) { set_cap(cap); }
    ~ClosingLedger() = default;

    bool take(std::uint64_t bytes) override
    {
        if (refuse_next) {
            close_now();
            return false;
        }
        const bool taken = av::ByteLedger::take(bytes);
        close_now();
        return taken;
    }
    void hold(std::uint64_t bytes) override
    {
        av::ByteLedger::hold(bytes);
        close_now();
    }

    void close_now()
    {
        if (closing == nullptr) return;
        SessionReservation *const closed = closing;
        closing = nullptr;
        static_cast<void>(closed->close());
    }

    SessionReservation *closing = nullptr;
    bool                refuse_next = false;
};

}

TEST(session_reservation, a_restore_that_races_a_close_leaves_nothing_idle_and_the_ledger_where_the_close_left_it)
{ ClosingLedger ledger(64u * mib);
  SessionReservation reservation;
  reservation.bind(&ledger);
  CHECK_EQ(reservation.grant(16u * mib, 0u), 16u * mib);
  CHECK_EQ(reservation.draw(8u * mib), 8u * mib);
  CHECK_EQ(ledger.used(), 8u * mib);
  ledger.closing = &reservation;
  reservation.restore(8u * mib);
  CHECK_EQ(reservation.idle(), 0u);
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(ledger.reserved(), 0u);
  reservation.give(4u * mib);
  CHECK_EQ(reservation.idle(), 0u); }

TEST(session_reservation, a_grant_that_races_a_close_gives_its_bytes_back_to_the_ledger)
{ ClosingLedger ledger(64u * mib);
  SessionReservation reservation;
  reservation.bind(&ledger);
  ledger.closing = &reservation;
  CHECK_EQ(reservation.grant(16u * mib, 0u), 0u);
  CHECK_EQ(reservation.idle(), 0u);
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(ledger.reserved(), 0u); }

TEST(session_reservation, a_refused_take_that_races_a_close_gives_what_it_drew_to_the_ledger)
{ ClosingLedger ledger(64u * mib);
  SessionReservation reservation;
  reservation.bind(&ledger);
  CHECK_EQ(reservation.grant(8u * mib, 0u), 8u * mib);
  ledger.closing = &reservation;
  ledger.refuse_next = true;
  CHECK(!reservation.take(16u * mib, false));
  CHECK_EQ(reservation.idle(), 0u);
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(ledger.reserved(), 0u); }

TEST(session_reservation, an_open_reservation_keeps_what_it_is_given_and_a_closed_one_passes_it_on)
{ ClosingLedger ledger(64u * mib);
  SessionReservation reservation;
  reservation.bind(&ledger);
  CHECK_EQ(reservation.grant(8u * mib, 0u), 8u * mib);
  CHECK(reservation.take(4u * mib, false));
  CHECK_EQ(reservation.idle(), 4u * mib);
  reservation.give(4u * mib);
  CHECK_EQ(reservation.idle(), 8u * mib);
  CHECK_EQ(reservation.close(), 8u * mib);
  CHECK_EQ(reservation.close(), 0u);
  CHECK_EQ(ledger.used(), 0u);
  CHECK(ledger.take(4u * mib));
  reservation.give(4u * mib);
  CHECK_EQ(reservation.idle(), 0u);
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(reservation.grant(4u * mib, 0u), 0u); }

// The ledger tells a reservation's idle room, which no driver has allocated, from what its takes spend on allocations.
TEST(session_reservation, the_ledger_counts_idle_room_reserved_and_what_a_take_spends_of_it_charged)
{ ClosingLedger ledger(64u * mib);
  SessionReservation reservation;
  reservation.bind(&ledger);
  CHECK_EQ(reservation.grant(10u * mib, 0u), 10u * mib);
  CHECK_EQ(ledger.reserved(), 10u * mib);
  CHECK_EQ(ledger.charged(), 0u);
  CHECK(reservation.take(4u * mib, false));
  CHECK_EQ(ledger.reserved(), 6u * mib);
  CHECK_EQ(ledger.charged(), 4u * mib);
  CHECK(reservation.take(8u * mib, true));
  CHECK_EQ(ledger.reserved(), 0u);
  CHECK_EQ(ledger.charged(), 12u * mib);
  reservation.give(5u * mib);
  CHECK_EQ(ledger.reserved(), 5u * mib);
  CHECK_EQ(ledger.used(), 12u * mib);
  CHECK_EQ(reservation.draw(3u * mib), 3u * mib);
  CHECK_EQ(ledger.reserved(), 2u * mib);
  CHECK_EQ(ledger.used(), 9u * mib);
  reservation.restore(3u * mib);
  CHECK_EQ(ledger.reserved(), 5u * mib);
  CHECK_EQ(ledger.used(), 12u * mib);
  CHECK_EQ(reservation.close(), 5u * mib);
  CHECK_EQ(ledger.reserved(), 0u);
  CHECK_EQ(ledger.charged(), 7u * mib);
  reservation.give(7u * mib);
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(ledger.reserved(), 0u); }

TEST(session_reservation, a_take_the_ledger_refuses_puts_the_idle_room_it_claimed_back_as_reserved)
{ ClosingLedger ledger(16u * mib);
  SessionReservation reservation;
  reservation.bind(&ledger);
  CHECK_EQ(reservation.grant(6u * mib, 0u), 6u * mib);
  CHECK(!reservation.take(32u * mib, false));
  CHECK_EQ(reservation.idle(), 6u * mib);
  CHECK_EQ(ledger.reserved(), 6u * mib);
  CHECK_EQ(ledger.charged(), 0u); }

TEST(session_reservation, lent_bytes_pass_through_the_ledger_and_the_unclaimed_part_is_recalled)
{ av::HostRamLedger ledger;
  ledger.budget(std::uint64_t{64} << 20u);
  av::SessionReservation reservation;
  CHECK_EQ(reservation.lend(1u), 0u);
  reservation.recall(1u);
  reservation.bind(&ledger);
  CHECK_EQ(reservation.grant(std::uint64_t{32} << 20u, 0u), std::uint64_t{32} << 20u);
  CHECK_EQ(reservation.lend(UINT64_MAX), std::uint64_t{32} << 20u);
  CHECK_EQ(reservation.lend(UINT64_MAX), 0u);
  CHECK_EQ(reservation.idle(), 0u);
  CHECK_EQ(ledger.passing(), std::uint64_t{32} << 20u);
  CHECK_EQ(ledger.used(), std::uint64_t{32} << 20u);
  reservation.recall(0u);
  CHECK_EQ(ledger.passing(), std::uint64_t{32} << 20u);
  reservation.recall(std::uint64_t{32} << 20u);
  CHECK_EQ(ledger.passing(), 0u);
  CHECK_EQ(ledger.used(), 0u);
  static_cast<void>(reservation.close()); }
