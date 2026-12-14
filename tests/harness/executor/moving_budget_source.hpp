#ifndef AV_MOVING_BUDGET_SOURCE_HPP
#define AV_MOVING_BUDGET_SOURCE_HPP

#include "executor/vram_budget_source.hpp"

#include <cstdint>

namespace av {

class MovingBudgetSource final : public VramBudgetSource {
public:
    bool device_local(std::uint64_t &budget_out, std::uint64_t &usage_out) override
    {
        budget_out = budget;
        usage_out = usage;
        return true;
    }

    std::uint64_t budget = 0u;
    std::uint64_t usage = 0u;
};

}

#endif
