#ifndef AV_CLAIM_RETURN_HPP
#define AV_CLAIM_RETURN_HPP

#include "executor/byte_ledger.hpp"

#include <cstdint>
#include <time.h>

namespace av {

// A memory object's ledger claim comes back when the host driver runs the object's destructor callback, which OpenCL
// lets it run after clReleaseMemObject has returned, on a thread of its own (NVIDIA does): a test reads the ledger once
// it holds what the test expects, or once patience_ms has passed, and judges what it read then.
class ClaimReturn {
public:
    static constexpr std::uint64_t patience_ms = 5000u;

    explicit ClaimReturn(const ByteLedger &ledger) : ledger_(ledger) {}
    ClaimReturn(const ClaimReturn &) = delete;
    ClaimReturn &operator=(const ClaimReturn &) = delete;

    std::uint64_t used_once(std::uint64_t expected) const
    {
        const std::uint64_t deadline = now_ms() + patience_ms;
        while (ledger_.used() != expected && now_ms() < deadline) {
            const timespec pause = {0, pause_nanoseconds};
            nanosleep(&pause, nullptr);
        }
        return ledger_.used();
    }

private:
    static constexpr long pause_nanoseconds = 1000000;

    std::uint64_t now_ms() const
    {
        timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<std::uint64_t>(now.tv_sec) * 1000u + static_cast<std::uint64_t>(now.tv_nsec) / 1000000u;
    }

    const ByteLedger &ledger_;
};

}

#endif
