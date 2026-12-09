#ifndef AV_CLAIM_RETURN_HPP
#define AV_CLAIM_RETURN_HPP

#include "executor/byte_ledger.hpp"
#include "harness/executor/driver_patience.hpp"

#include <cstdint>

namespace av {

// A memory object's ledger claim comes back when the host driver runs the object's destructor callback, which OpenCL
// lets it run after clReleaseMemObject has returned: a test reads the ledger once it holds what the test expects, or
// once the driver's patience has run out, and judges what it read then.
class ClaimReturn {
public:
    explicit ClaimReturn(const ByteLedger &ledger) : ledger_(ledger) {}
    ClaimReturn(const ClaimReturn &) = delete;
    ClaimReturn &operator=(const ClaimReturn &) = delete;

    std::uint64_t used_once(std::uint64_t expected) const
    {
        static_cast<void>(DriverPatience().waited([this, expected] { return ledger_.used() == expected; }));
        return ledger_.used();
    }

private:
    const ByteLedger &ledger_;
};

}

#endif
