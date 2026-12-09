#include "guest/suite/vsync_scenario.hpp"

#include "core/trace/function_scope.hpp"
#include "guest/kmt/kmt.hpp"
#include "guest/kmt/adapter_search.hpp"
#include "guest/suite/guest_session.hpp"
#include "proto/escape/vblank_count_record.hpp"

namespace av {

VsyncScenario::VsyncScenario(Kmt &kmt, GuestReport &report, const AdapterSearch &search)
    : kmt_(kmt), search_(search), steps_(kmt, report, "vsync"), blanks_{}, blank_ns_{}, waits_(0u), doubled_(0u),
      skipped_(0u), late_(0u), expected_centihertz_(expected_hz * 100u)
      {
          AV_SCOPE("VsyncScenario::VsyncScenario");
      }

void VsyncScenario::run()
{
    AV_SCOPE("VsyncScenario::run");
    if (steps_.check("adapter", search_.found() ? Status::ok : Status::not_found) != Status::ok) return;
    GuestSession session(kmt_, search_.adapter());
    Status       status = steps_.check("device", session.open_device());
    uint32_t millihz = 0u;
    if (status == Status::ok && kmt_.refresh_millihz(search_.adapter(), source, millihz) == Status::ok)
        expected_centihertz_ = millihz / 10u;
    if (status == Status::ok) status = steps_.check("blanks", count(session));
    if (status == Status::ok) report_blanks();
    steps_.check_teardown(session);
}

Status VsyncScenario::count(GuestSession &session)
{
    AV_SCOPE("VsyncScenario::count");
    // Each interval is measured in the display's own blank interval over the whole run, so the waits are judged once
    // they are all in.
    for (uint32_t wait = 0u; wait <= counted_blanks; wait++) {
        VblankCountRecord blank;
        const Status      status = await_blank(session, blank);
        if (status != Status::ok) return status;
        blanks_[wait] = blank.reported();
        blank_ns_[wait] = blank.reported_ns();
        waits_ = wait + 1u;
    }
    judge();
    return Status::ok;
}

Status VsyncScenario::await_blank(GuestSession &session, VblankCountRecord &blank)
{
    AV_SCOPE("VsyncScenario::await_blank");
    const Status status = session.await_vertical_blank(source);
    if (status != Status::ok) return status;
    return session.count_blanks(blank);
}

void VsyncScenario::judge()
{
    AV_SCOPE("VsyncScenario::judge");
    const uint64_t period = display_period();
    for (uint32_t wait = 1u; wait < waits_; wait++) judge_interval(wait, period);
}

void VsyncScenario::judge_interval(uint32_t wait, uint64_t period)
{
    AV_SCOPE("VsyncScenario::judge_interval");
    if (blanks_[wait] <= blanks_[wait - 1u]) {
        doubled_++;
        return;
    }
    const uint64_t produced = blanks_[wait] - blanks_[wait - 1u];
    if (period == 0u) {
        doubled_ += static_cast<uint32_t>(produced);
        return;
    }
    // The display made these blanks in this time whenever the guest looked, so lateness moves neither: only an interval
    // half a blank longer than the blanks it holds is a skip, and half a blank shorter a doubled blank. The blanks the
    // display owed and made that the wait did not return for are the guest's.
    const uint64_t passed = blank_ns_[wait] > blank_ns_[wait - 1u] ? blank_ns_[wait] - blank_ns_[wait - 1u] : 0u;
    const uint64_t most = (2u * passed + period) / (2u * period);
    const uint64_t least = 2u * passed > period ? (2u * passed + period - 1u) / (2u * period) : 0u;
    if (most > produced) skipped_ += static_cast<uint32_t>(most - produced);
    if (produced > least) doubled_ += static_cast<uint32_t>(produced - least);
    const uint64_t owed = produced < least ? produced : least;
    if (owed > 1u) late_ += static_cast<uint32_t>(owed - 1u);
}

uint64_t VsyncScenario::display_period() const
{
    AV_SCOPE("VsyncScenario::display_period");
    uint64_t blanks = 0u;
    uint64_t elapsed = 0u;
    return spanned(blanks, elapsed) ? elapsed / blanks : 0u;
}

bool VsyncScenario::spanned(uint64_t &blanks, uint64_t &elapsed) const
{
    AV_SCOPE("VsyncScenario::spanned");
    if (waits_ < 2u || blanks_[waits_ - 1u] <= blanks_[0] || blank_ns_[waits_ - 1u] <= blank_ns_[0]) return false;
    blanks = blanks_[waits_ - 1u] - blanks_[0];
    elapsed = blank_ns_[waits_ - 1u] - blank_ns_[0];
    return true;
}

void VsyncScenario::report_blanks()
{
    AV_SCOPE("VsyncScenario::report_blanks");
    static_cast<void>(steps_.check_measured("doubled", doubled_ == 0u ? Status::ok : Status::conflict, doubled_));
    static_cast<void>(steps_.check_measured("skipped", skipped_ == 0u ? Status::ok : Status::conflict, skipped_));
    static_cast<void>(steps_.check_measured("late", Status::ok, late_));
    static_cast<void>(steps_.check_measured("rate", paced() ? Status::ok : Status::conflict, rate_centihertz()));
}

uint32_t VsyncScenario::rate_centihertz() const
{
    AV_SCOPE("VsyncScenario::rate_centihertz");
    uint64_t blanks = 0u;
    uint64_t elapsed = 0u;
    return spanned(blanks, elapsed) ? static_cast<uint32_t>(blanks * centihertz_nanoseconds / elapsed) : 0u;
}

uint32_t VsyncScenario::doubled() const
{
    AV_SCOPE("VsyncScenario::doubled");
    return doubled_;
}

uint32_t VsyncScenario::skipped() const
{
    AV_SCOPE("VsyncScenario::skipped");
    return skipped_;
}

uint32_t VsyncScenario::late() const
{
    AV_SCOPE("VsyncScenario::late");
    return late_;
}

uint32_t VsyncScenario::off_refresh(uint32_t centihertz) const
{
    AV_SCOPE("VsyncScenario::off_refresh");
    return centihertz > expected_centihertz_ ? centihertz - expected_centihertz_ : expected_centihertz_ - centihertz;
}

bool VsyncScenario::near_refresh(uint32_t centihertz) const
{
    AV_SCOPE("VsyncScenario::near_refresh");
    return centihertz != 0u &&
           uint64_t{off_refresh(centihertz)} * 100u <= uint64_t{expected_centihertz_} * tolerance_percent;
}

bool VsyncScenario::paced() const
{
    AV_SCOPE("VsyncScenario::paced");
    return near_refresh(rate_centihertz());
}

}
