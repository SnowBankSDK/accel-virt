#ifndef AV_DRIVER_PATIENCE_HPP
#define AV_DRIVER_PATIENCE_HPP

#include <cstdint>
#include <time.h>

namespace av {

// A host driver may run a callback after the call that set it off has returned, on a thread of its own (NVIDIA's
// OpenCL does): a test waits for what that callback does, for at most patience_ms, and judges what it sees then.
class DriverPatience {
public:
    static constexpr std::uint64_t patience_ms = 5000u;

    DriverPatience() : deadline_ms_(now_ms() + patience_ms) {}

    template <typename Condition>
    bool waited(Condition holds) const
    {
        while (!holds() && now_ms() < deadline_ms_) {
            const timespec pause = {0, pause_nanoseconds};
            nanosleep(&pause, nullptr);
        }
        return holds();
    }

private:
    static constexpr long pause_nanoseconds = 1000000;

    std::uint64_t now_ms() const
    {
        timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<std::uint64_t>(now.tv_sec) * 1000u + static_cast<std::uint64_t>(now.tv_nsec) / 1000000u;
    }

    std::uint64_t deadline_ms_;
};

}

#endif
