#ifndef AV_VSYNC_SCENARIO_HPP
#define AV_VSYNC_SCENARIO_HPP

#include "guest/suite/scenario_steps.hpp"

#include <stdint.h>

namespace av {

class AdapterSearch;
class GuestReport;
class GuestSession;
class Kmt;

class VsyncScenario {
public:
    static constexpr uint32_t expected_hz = 60u;
    static constexpr uint32_t tolerance_percent = 5u;
    static constexpr uint32_t counted_blanks = 600u;
    static constexpr uint32_t window_blanks = 10u;
    static constexpr uint32_t source = 0u;

    VsyncScenario(Kmt &kmt, GuestReport &report, const AdapterSearch &search);

    void run();

    uint32_t rate_centihertz() const;
    uint32_t caught_centihertz() const;
    bool     paced() const;

private:
    [[nodiscard]] Status count(GuestSession &session);
    [[nodiscard]] Status await_wake(GuestSession &session);
    void                 note_window(uint64_t span);
    uint32_t             window_centihertz(uint64_t span) const;
    uint32_t             off_refresh(uint32_t centihertz) const;
    bool                 near_refresh(uint32_t centihertz) const;

    Kmt                 &kmt_;
    const AdapterSearch &search_;
    ScenarioSteps        steps_;
    uint32_t             blanks_;
    uint64_t             first_tick_;
    uint64_t             last_tick_;
    uint64_t             woke_[window_blanks];
    uint32_t             wakes_;
    uint64_t             last_span_;
    uint64_t             shortest_window_;
    uint64_t             longest_window_;
    uint64_t             frequency_;
    uint32_t             expected_centihertz_;
};

}

#endif
