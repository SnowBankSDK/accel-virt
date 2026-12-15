#include "executor/session_reservation.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/byte_ledger.hpp"
#include "executor/ledger_relief.hpp"

namespace av {

SessionReservation::SessionReservation() : ledger_(nullptr), state_(closed_bit)
{
    AV_SCOPE("SessionReservation::SessionReservation");
}

void SessionReservation::bind(ByteLedger *ledger)
{
    AV_SCOPE("SessionReservation::bind");
    static_cast<void>(close());
    ledger_ = ledger;
    __atomic_store_n(&state_, ledger != nullptr ? uint64_t{0} : closed_bit, __ATOMIC_RELEASE);
}

bool SessionReservation::binds(const ByteLedger *ledger) const
{
    AV_SCOPE("SessionReservation::binds");
    return ledger != nullptr && ledger_ == ledger;
}

uint64_t SessionReservation::grant(uint64_t bytes, uint64_t least)
{
    AV_SCOPE("SessionReservation::grant");
    if (bytes == 0u || ledger_ == nullptr) return bytes;
    if ((__atomic_load_n(&state_, __ATOMIC_ACQUIRE) & closed_bit) != 0u) return 0u;
    if (reserve(bytes)) return bytes;
    LedgerRelief *const relief = ledger_->relief();
    if (relief != nullptr) relief->relieve(*ledger_, nullptr);
    if (reserve(bytes)) return bytes;
    return least != 0u && least < bytes && reserve(least) ? least : 0u;
}

bool SessionReservation::reserve(uint64_t bytes)
{
    AV_SCOPE("SessionReservation::reserve");
    if (!ledger_->reserve(bytes)) return false;
    if (keep(bytes)) return true;
    ledger_->release(bytes);
    return false;
}

bool SessionReservation::take(uint64_t bytes, bool session)
{
    AV_SCOPE("SessionReservation::take");
    if (ledger_ == nullptr) return true;
    const uint64_t claimed = claim(bytes);
    ledger_->spend_reserved(claimed);
    const uint64_t rest = bytes - claimed;
    if (rest == 0u || (session ? ledger_->take_session(rest) : ledger_->take(rest))) return true;
    give(claimed);
    return false;
}

void SessionReservation::give(uint64_t bytes)
{
    AV_SCOPE("SessionReservation::give");
    if (ledger_ == nullptr || bytes == 0u) return;
    if (keep(bytes)) ledger_->refill_reserved(bytes);
    else ledger_->give(bytes);
}

uint64_t SessionReservation::draw(uint64_t bytes)
{
    AV_SCOPE("SessionReservation::draw");
    if (ledger_ == nullptr) return 0u;
    const uint64_t claimed = claim(bytes);
    if (claimed != 0u) ledger_->release(claimed);
    return claimed;
}

// The session's idle bytes pass to an allocator that takes from the ledger itself: they stay admitted on the way.
uint64_t SessionReservation::lend(uint64_t bytes)
{
    AV_SCOPE("SessionReservation::lend");
    if (ledger_ == nullptr) return 0u;
    const uint64_t claimed = claim(bytes);
    if (claimed != 0u) ledger_->pass(claimed);
    return claimed;
}

void SessionReservation::recall(uint64_t bytes)
{
    AV_SCOPE("SessionReservation::recall");
    if (ledger_ != nullptr && bytes != 0u) ledger_->recall(bytes);
}

void SessionReservation::restore(uint64_t bytes)
{
    AV_SCOPE("SessionReservation::restore");
    if (ledger_ == nullptr || bytes == 0u || (__atomic_load_n(&state_, __ATOMIC_ACQUIRE) & closed_bit) != 0u) return;
    ledger_->hold(bytes);
    if (keep(bytes)) ledger_->refill_reserved(bytes);
    else ledger_->give(bytes);
}

void SessionReservation::surrender(uint64_t bytes)
{
    AV_SCOPE("SessionReservation::surrender");
    static_cast<void>(draw(bytes));
}

uint64_t SessionReservation::close()
{
    AV_SCOPE("SessionReservation::close");
    const uint64_t claimed = __atomic_exchange_n(&state_, closed_bit, __ATOMIC_ACQ_REL) & ~closed_bit;
    if (ledger_ == nullptr) return 0u;
    if (claimed != 0u) ledger_->release(claimed);
    return claimed;
}

uint64_t SessionReservation::idle() const
{
    AV_SCOPE("SessionReservation::idle");
    return __atomic_load_n(&state_, __ATOMIC_ACQUIRE) & ~closed_bit;
}

uint64_t SessionReservation::admissible() const
{
    AV_SCOPE("SessionReservation::admissible");
    if (ledger_ == nullptr) return UINT64_MAX;
    const uint64_t room = ledger_->admissible();
    const uint64_t held = idle();
    return room > UINT64_MAX - held ? UINT64_MAX : room + held;
}

uint64_t SessionReservation::claim(uint64_t bytes)
{
    AV_SCOPE("SessionReservation::claim");
    uint64_t state = __atomic_load_n(&state_, __ATOMIC_ACQUIRE);
    uint64_t claimed = 0u;
    do {
        const uint64_t idle = state & ~closed_bit;
        claimed = bytes < idle ? bytes : idle;
    } while (claimed != 0u &&
             !__atomic_compare_exchange_n(&state_, &state, state - claimed, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return claimed;
}

// The open bit and the idle bytes share one word so a close() cannot slip between the check and the add and leave
// bytes in a reservation nothing will ever give back.
bool SessionReservation::keep(uint64_t bytes)
{
    AV_SCOPE("SessionReservation::keep");
    uint64_t state = __atomic_load_n(&state_, __ATOMIC_ACQUIRE);
    do {
        if ((state & closed_bit) != 0u || bytes > ~closed_bit - state) return false;
    } while (!__atomic_compare_exchange_n(&state_, &state, state + bytes, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return true;
}

}
