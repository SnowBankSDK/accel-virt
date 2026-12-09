#include "guest/suite/vsync_scenario.hpp"

#include "core/trace/function_scope.hpp"
#include "guest/kmt/kmt.hpp"
#include "guest/kmt/adapter_search.hpp"
#include "guest/suite/guest_session.hpp"
#include "proto/escape/vblank_count_record.hpp"

namespace av {

VsyncScenario::VsyncScenario(Kmt &kmt, GuestReport &report, const AdapterSearch &search)
    : kmt_(kmt), search_(search), steps_(kmt, report, "vsync"), first_blank_(0u), first_ns_(0u), last_blank_(0u),
      last_ns_(0u), doubled_(0u), skipped_(0u), late_(0u), expected_centihertz_(expected_hz * 100u)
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
    VblankCountRecord blank;
    Status            status = await_blank(session, blank);
    if (status != Status::ok) return status;
    first_blank_ = blank.reported();
    first_ns_ = blank.reported_ns();
    last_blank_ = first_blank_;
    last_ns_ = first_ns_;
    for (uint32_t counted = 0u; counted < counted_blanks; counted++) {
        status = await_blank(session, blank);
        if (status != Status::ok) return status;
        judge(blank);
    }
    return Status::ok;
}

Status VsyncScenario::await_blank(GuestSession &session, VblankCountRecord &blank)
{
    AV_SCOPE("VsyncScenario::await_blank");
    const Status status = session.await_vertical_blank(source);
    if (status != Status::ok) return status;
    return session.count_blanks(blank);
}

void VsyncScenario::judge(const VblankCountRecord &blank)
{
    AV_SCOPE("VsyncScenario::judge");
    if (blank.reported() <= last_blank_) {
        doubled_++;
        return;
    }
    // The blanks that passed before the wait switched reporting on were the guest's to miss; once the wait has switched
    // it on, only the next blank may end it. Reporting left on since before the last wake cannot tell the two apart, so
    // there every blank the guest did not see is its own lateness.
    const uint64_t unseen = blank.reported() - last_blank_ - 1u;
    const bool     armed_by_this_wait = blank.armed() >= last_blank_;
    const uint64_t slept = armed_by_this_wait && blank.reported() > blank.armed() + 1u
                               ? blank.reported() - blank.armed() - 1u
                               : 0u;
    skipped_ += static_cast<uint32_t>(slept);
    late_ += static_cast<uint32_t>(unseen - slept);
    last_blank_ = blank.reported();
    last_ns_ = blank.reported_ns();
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
    const uint64_t elapsed = last_ns_ - first_ns_;
    if (elapsed == 0u) return 0u;
    return static_cast<uint32_t>((last_blank_ - first_blank_) * centihertz_nanoseconds / elapsed);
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
