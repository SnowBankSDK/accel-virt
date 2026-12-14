#include "executor/byte_ledger.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

ByteLedger::ByteLedger() : cap_(UINT64_MAX), used_(0u), reserved_(0u), refusals_(0u), relief_(nullptr)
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
