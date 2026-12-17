#ifndef AV_HOST_SILENCE_HPP
#define AV_HOST_SILENCE_HPP

#include <stdint.h>

namespace av {

class HostWatch;
class Kmt;

// How long the host has shown no sign of work during one wait. Threads wait on one transport at once, each with a
// silence of its own: with one clock between them, a thread that read the time before another noted a move counted
// the host silent for longer than it had run.
class HostSilence {
public:
    static constexpr uint64_t longest_seconds = 30u;

    HostSilence(Kmt &kmt, const HostWatch &watch);
    HostSilence(const HostSilence &) = delete;
    HostSilence &operator=(const HostSilence &) = delete;

    bool keeps_waiting();

private:
    bool moved();

    Kmt             &kmt_;
    const HostWatch &watch_;
    uint64_t         head_;
    uint64_t         completed_;
    uint64_t         progress_;
    uint64_t         beat_;
    uint64_t         last_moved_;
    bool             timing_;
};

}

#endif
