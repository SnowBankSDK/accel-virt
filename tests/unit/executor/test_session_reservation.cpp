#include "executor/byte_ledger.hpp"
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
  reservation.give(4u * mib);
  CHECK_EQ(reservation.idle(), 0u); }

TEST(session_reservation, a_grant_that_races_a_close_gives_its_bytes_back_to_the_ledger)
{ ClosingLedger ledger(64u * mib);
  SessionReservation reservation;
  reservation.bind(&ledger);
  ledger.closing = &reservation;
  CHECK_EQ(reservation.grant(16u * mib, 0u), 0u);
  CHECK_EQ(reservation.idle(), 0u);
  CHECK_EQ(ledger.used(), 0u); }

TEST(session_reservation, a_refused_take_that_races_a_close_gives_what_it_drew_to_the_ledger)
{ ClosingLedger ledger(64u * mib);
  SessionReservation reservation;
  reservation.bind(&ledger);
  CHECK_EQ(reservation.grant(8u * mib, 0u), 8u * mib);
  ledger.closing = &reservation;
  ledger.refuse_next = true;
  CHECK(!reservation.take(16u * mib, false));
  CHECK_EQ(reservation.idle(), 0u);
  CHECK_EQ(ledger.used(), 0u); }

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
