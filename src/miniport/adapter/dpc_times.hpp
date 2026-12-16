#ifndef AV_DPC_TIMES_HPP
#define AV_DPC_TIMES_HPP

#include "core/platform/platform.hpp"

#include <stdint.h>

namespace av {

class StateWriter;

// What the adapter's DPC costs the CPUs it runs on: how long each run waited for the run before it on another CPU,
// and how long it then took. A CPU waits at dispatch level, so both are time no thread of that CPU runs.
class DpcTimes {
public:
    explicit DpcTimes(Platform &platform);
    DpcTimes(const DpcTimes &) = delete;
    DpcTimes &operator=(const DpcTimes &) = delete;

    void ran(uint64_t asked, uint64_t entered, uint64_t left);
    void report(StateWriter &writer);

private:
    static constexpr uint64_t a_millisecond = 10000u;

    Platform &platform_;
    uint64_t  runs_;
    uint64_t  waited_;
    uint64_t  waited_worst_;
    uint64_t  waited_over_a_millisecond_;
    uint64_t  took_;
    uint64_t  took_worst_;
    uint64_t  took_over_a_millisecond_;
};

}

#endif
