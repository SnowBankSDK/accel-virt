#ifndef AV_ICD_POLL_PAUSE_HPP
#define AV_ICD_POLL_PAUSE_HPP

#include "guest/transport/counter_spin.hpp"

#include <stdint.h>

namespace av {
class Kmt;
}

namespace av::icd {

class PollPause {
public:
    static constexpr uint64_t spin_us = 1000u;
    // An ask is a call to the host under the connection's send lock. Asked back to back, a wait sent about 375 a
    // millisecond and kept the lock from the device's other threads; this far apart it sends 20 and learns of the
    // end at most this much later.
    static constexpr uint64_t apart_us = 50u;

    explicit PollPause(Kmt &kmt);
    PollPause(const PollPause &) = delete;
    PollPause &operator=(const PollPause &) = delete;

    bool spinning();
    void rest();
    void between();
    void apart();

private:
    Kmt        &kmt_;
    CounterSpin spin_;
};

}

#endif
