#ifndef AV_VSYNC_SCENARIO_HPP
#define AV_VSYNC_SCENARIO_HPP

#include "guest/suite/scenario_steps.hpp"

#include <stdint.h>

namespace av {

class AdapterSearch;
class GuestReport;
class GuestSession;
class Kmt;
class VblankCountRecord;

class VsyncScenario {
public:
    static constexpr uint32_t expected_hz = 60u;
    static constexpr uint32_t tolerance_percent = 5u;
    static constexpr uint32_t counted_blanks = 600u;
    static constexpr uint32_t source = 0u;
    static constexpr uint64_t centihertz_nanoseconds = 100000000000u;

    VsyncScenario(Kmt &kmt, GuestReport &report, const AdapterSearch &search);

    void run();

    uint32_t rate_centihertz() const;
    uint32_t doubled() const;
    uint32_t skipped() const;
    uint32_t late() const;
    bool     paced() const;

private:
    [[nodiscard]] Status count(GuestSession &session);
    [[nodiscard]] Status await_blank(GuestSession &session, VblankCountRecord &blank);
    void                 judge();
    void                 judge_interval(uint32_t wait, uint64_t period);
    uint64_t             display_period() const;
    bool                 spanned(uint64_t &blanks, uint64_t &elapsed) const;
    void                 report_blanks();
    uint32_t             off_refresh(uint32_t centihertz) const;
    bool                 near_refresh(uint32_t centihertz) const;

    Kmt                 &kmt_;
    const AdapterSearch &search_;
    ScenarioSteps        steps_;
    uint64_t             blanks_[counted_blanks + 1u];
    uint64_t             blank_ns_[counted_blanks + 1u];
    uint32_t             waits_;
    uint32_t             doubled_;
    uint32_t             skipped_;
    uint32_t             late_;
    uint32_t             expected_centihertz_;
};

}

#endif
