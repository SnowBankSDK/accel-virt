#ifndef AV_STALLING_LEDGER_HPP
#define AV_STALLING_LEDGER_HPP

#include "executor/byte_ledger.hpp"

#include <cstdint>
#include <sched.h>
#include <time.h>

namespace av {

// A ledger whose next give holds the thread giving back - a host driver's thread running a destructor callback -
// inside it until the test starts to end the claim's owner, then long enough for an owner that does not wait for that
// thread to be gone, and notes whether it was.
class StallingLedger final : public ByteLedger {
public:
    static constexpr std::uint64_t patience_ms = 5000u;

    StallingLedger() : armed_(false), inside_(false), ending_(false), ended_(false), saw_end_(false) {}
    StallingLedger(const StallingLedger &) = delete;
    StallingLedger &operator=(const StallingLedger &) = delete;

    void give(std::uint64_t bytes) override
    {
        if (__atomic_exchange_n(&armed_, false, __ATOMIC_ACQ_REL)) stall();
        ByteLedger::give(bytes);
    }

    void arm() { __atomic_store_n(&armed_, true, __ATOMIC_RELEASE); }
    bool wait_inside() const { return waited(inside_); }
    void ending() { __atomic_store_n(&ending_, true, __ATOMIC_RELEASE); }
    void ended() { __atomic_store_n(&ended_, true, __ATOMIC_RELEASE); }
    bool saw_end() const { return __atomic_load_n(&saw_end_, __ATOMIC_ACQUIRE); }

private:
    static constexpr long outlast_nanoseconds = 100000000;

    std::uint64_t now_ms() const
    {
        timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<std::uint64_t>(now.tv_sec) * 1000u + static_cast<std::uint64_t>(now.tv_nsec) / 1000000u;
    }

    bool waited(const bool &flag) const
    {
        const std::uint64_t deadline = now_ms() + patience_ms;
        while (!__atomic_load_n(&flag, __ATOMIC_ACQUIRE) && now_ms() < deadline) sched_yield();
        return __atomic_load_n(&flag, __ATOMIC_ACQUIRE);
    }

    void stall()
    {
        __atomic_store_n(&inside_, true, __ATOMIC_RELEASE);
        static_cast<void>(waited(ending_));
        const timespec pause = {0, outlast_nanoseconds};
        nanosleep(&pause, nullptr);
        __atomic_store_n(&saw_end_, __atomic_load_n(&ended_, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    }

    bool armed_;
    bool inside_;
    bool ending_;
    bool ended_;
    bool saw_end_;
};

}

#endif
