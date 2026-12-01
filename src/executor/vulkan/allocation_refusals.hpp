#ifndef AV_ALLOCATION_REFUSALS_HPP
#define AV_ALLOCATION_REFUSALS_HPP

#include "core/log/log_cadence.hpp"

#include <stdint.h>

namespace av {

class AllocationRefusals {
public:
    static constexpr uint32_t kinds = 16u;

    AllocationRefusals();
    AllocationRefusals(const AllocationRefusals &) = delete;
    AllocationRefusals &operator=(const AllocationRefusals &) = delete;

    [[nodiscard]] bool hear(uint32_t host_type, int32_t code, uint64_t &seen);

private:
    LogCadence &cadence_of(uint32_t host_type, int32_t code);

    uint32_t   types_[kinds];
    int32_t    codes_[kinds];
    LogCadence cadences_[kinds];
    uint32_t   known_;
    LogCadence others_;
};

}

#endif
