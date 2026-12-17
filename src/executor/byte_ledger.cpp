#include "executor/byte_ledger.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

ByteLedger::ByteLedger() : cap_(UINT64_MAX), used_(0u), reserved_(0u), passing_(0u), refusals_(0u), relief_(nullptr)
{
    AV_SCOPE("ByteLedger::ByteLedger");
}

void ByteLedger::set_cap(uint64_t cap)
{
    AV_SCOPE("ByteLedger::set_cap");
    __atomic_store_n(&cap_, cap, __ATOMIC_RELEASE);
}

void ByteLedger::refuse()
{
    AV_SCOPE("ByteLedger::refuse");
    __atomic_fetch_add(&refusals_, 1u, __ATOMIC_RELAXED);
}

bool ByteLedger::take(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::take");
    const uint64_t cap = __atomic_load_n(&cap_, __ATOMIC_ACQUIRE);
    uint64_t       used = __atomic_load_n(&used_, __ATOMIC_RELAXED);
    for (;;) {
        if (bytes > cap || used > cap - bytes) {
            __atomic_fetch_add(&refusals_, 1u, __ATOMIC_RELAXED);
            return false;
        }
        if (__atomic_compare_exchange_n(&used_, &used, used + bytes, true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            return true;
    }
}

bool ByteLedger::take_session(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::take_session");
    return take(bytes);
}

void ByteLedger::give(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::give");
    uint64_t used = __atomic_load_n(&used_, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&used_, &used, bytes > used ? 0u : used - bytes, true, __ATOMIC_ACQ_REL,
                                        __ATOMIC_RELAXED)) {
    }
}

void ByteLedger::hold(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::hold");
    uint64_t used = __atomic_load_n(&used_, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&used_, &used, bytes > UINT64_MAX - used ? UINT64_MAX : used + bytes, true,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
    }
}

// Only a GPU's video memory is paged out by its driver: any other ledger keeps no count of it.
void ByteLedger::paged_out(uint64_t)
{
    AV_SCOPE("ByteLedger::paged_out");
}

void ByteLedger::paged_back(uint64_t)
{
    AV_SCOPE("ByteLedger::paged_back");
}

// Reserved bytes are room a reservation holds for its session before anything is allocated in it: used like any
// other, but no driver has allocated them, so what the driver counts used is only the charged part (VramLedger).
bool ByteLedger::reserve(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::reserve");
    if (!take(bytes)) return false;
    refill_reserved(bytes);
    return true;
}

void ByteLedger::release(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::release");
    give(bytes);
    lessen_reserved(bytes);
}

void ByteLedger::spend_reserved(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::spend_reserved");
    lessen_reserved(bytes);
}

// Reserved bytes on their way to an allocator that takes from this ledger itself: they stay used, so nothing else is
// admitted into their room, and the next takes are covered by them before any is judged. recall() gives back the
// part no take claimed.
void ByteLedger::pass(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::pass");
    lessen_reserved(bytes);
    return_passing(bytes);
}

void ByteLedger::recall(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::recall");
    const uint64_t unclaimed = claim_passing(bytes);
    if (unclaimed != 0u) give(unclaimed);
}

uint64_t ByteLedger::claim_passing(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::claim_passing");
    uint64_t passing = __atomic_load_n(&passing_, __ATOMIC_ACQUIRE);
    uint64_t claimed = 0u;
    do {
        claimed = bytes < passing ? bytes : passing;
    } while (claimed != 0u &&
             !__atomic_compare_exchange_n(&passing_, &passing, passing - claimed, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return claimed;
}

void ByteLedger::return_passing(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::return_passing");
    uint64_t passing = __atomic_load_n(&passing_, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&passing_, &passing, bytes > UINT64_MAX - passing ? UINT64_MAX : passing + bytes,
                                        true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
    }
}

// A lease is granted for the bytes the guest computes from an object's description, and the host's layout can add its
// alignment and compression data to them. The guest has answered its application by then, so that excess is counted
// and not judged. It is bounded: a small lease does not admit a large allocation.
bool ByteLedger::layout_excess(uint64_t covered, uint64_t rest) const
{
    AV_SCOPE("ByteLedger::layout_excess");
    return covered != 0u && (rest <= least_layout_excess || rest <= covered / layout_excess_share);
}

uint64_t ByteLedger::passing() const
{
    AV_SCOPE("ByteLedger::passing");
    return __atomic_load_n(&passing_, __ATOMIC_ACQUIRE);
}

void ByteLedger::refill_reserved(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::refill_reserved");
    uint64_t reserved = __atomic_load_n(&reserved_, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&reserved_, &reserved, bytes > UINT64_MAX - reserved ? UINT64_MAX : reserved + bytes,
                                        true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
    }
}

void ByteLedger::lessen_reserved(uint64_t bytes)
{
    AV_SCOPE("ByteLedger::lessen_reserved");
    uint64_t reserved = __atomic_load_n(&reserved_, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&reserved_, &reserved, bytes > reserved ? 0u : reserved - bytes, true,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
    }
}

void ByteLedger::relieve_by(LedgerRelief *relief)
{
    AV_SCOPE("ByteLedger::relieve_by");
    __atomic_store_n(&relief_, relief, __ATOMIC_RELEASE);
}

LedgerRelief *ByteLedger::relief() const
{
    AV_SCOPE("ByteLedger::relief");
    return __atomic_load_n(&relief_, __ATOMIC_ACQUIRE);
}

uint64_t ByteLedger::admissible() const
{
    AV_SCOPE("ByteLedger::admissible");
    return free_bytes();
}

uint64_t ByteLedger::advertised() const
{
    AV_SCOPE("ByteLedger::advertised");
    return cap();
}

uint64_t ByteLedger::cap() const
{
    AV_SCOPE("ByteLedger::cap");
    return __atomic_load_n(&cap_, __ATOMIC_ACQUIRE);
}

uint64_t ByteLedger::used() const
{
    AV_SCOPE("ByteLedger::used");
    return __atomic_load_n(&used_, __ATOMIC_ACQUIRE);
}

uint64_t ByteLedger::reserved() const
{
    AV_SCOPE("ByteLedger::reserved");
    return __atomic_load_n(&reserved_, __ATOMIC_ACQUIRE);
}

uint64_t ByteLedger::charged() const
{
    AV_SCOPE("ByteLedger::charged");
    const uint64_t reserved = this->reserved();
    const uint64_t used = this->used();
    return used > reserved ? used - reserved : 0u;
}

uint64_t ByteLedger::free_bytes() const
{
    AV_SCOPE("ByteLedger::free_bytes");
    const uint64_t cap = this->cap();
    const uint64_t used = this->used();
    return used < cap ? cap - used : 0u;
}

uint64_t ByteLedger::refusals() const
{
    AV_SCOPE("ByteLedger::refusals");
    return __atomic_load_n(&refusals_, __ATOMIC_RELAXED);
}

}
