#include "guest/suite/vsync_scenario.hpp"

#include "core/trace/function_scope.hpp"
#include "guest/kmt/kmt.hpp"
#include "guest/kmt/adapter_search.hpp"
#include "guest/suite/guest_session.hpp"

namespace av {

VsyncScenario::VsyncScenario(Kmt &kmt, GuestReport &report, const AdapterSearch &search)
    : kmt_(kmt), search_(search), steps_(kmt, report, "vsync"), blanks_(0u), first_tick_(0u), last_tick_(0u),
      woke_{}, wakes_(0u), last_span_(0u), shortest_window_(UINT64_MAX), longest_window_(0u), frequency_(0u),
      expected_centihertz_(expected_hz * 100u)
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
    if (status == Status::ok)
        static_cast<void>(steps_.check_measured("rate", paced() ? Status::ok : Status::conflict,
                                                rate_centihertz()));
    if (status == Status::ok) {
        const uint32_t caught = caught_centihertz();
        static_cast<void>(steps_.check_measured("caught", near_refresh(caught) ? Status::ok : Status::conflict, caught));
    }
    steps_.check_teardown(session);
}

Status VsyncScenario::count(GuestSession &session)
{
    AV_SCOPE("VsyncScenario::count");
    // A blank at either end of the wakes falls in one window only, where a read the scheduler delayed looks the same,
    // so the counted blanks lie one wake inside both ends and each of them falls in at least two windows.
    Status status = await_wake(session);
    if (status == Status::ok) status = await_wake(session);
    if (status != Status::ok) return status;
    first_tick_ = woke_[1u];
    last_tick_ = first_tick_;
    while (blanks_ < counted_blanks) {
        status = await_wake(session);
        if (status != Status::ok) return status;
        last_tick_ = woke_[(wakes_ - 1u) % window_blanks];
        blanks_++;
    }
    return await_wake(session);
}

Status VsyncScenario::await_wake(GuestSession &session)
{
    AV_SCOPE("VsyncScenario::await_wake");
    const Status status = session.await_vertical_blank(source);
    if (status != Status::ok) return status;
    const uint64_t woke = kmt_.performance_counter(frequency_);
    uint64_t &window_start = woke_[wakes_ % window_blanks];
    if (wakes_ >= window_blanks) note_window(woke - window_start);
    window_start = woke;
    wakes_++;
    return status;
}

void VsyncScenario::note_window(uint64_t span)
{
    AV_SCOPE("VsyncScenario::note_window");
    // A read the scheduler delays moves one end of two windows a window apart, in opposite directions, while a doubled
    // or missed blank moves every window that holds it: a window counts only as far as the one before it agrees.
    if (wakes_ > window_blanks) {
        const uint64_t longer = last_span_ > span ? last_span_ : span;
        const uint64_t shorter = last_span_ < span ? last_span_ : span;
        if (longer < shortest_window_) shortest_window_ = longer;
        if (shorter > longest_window_) longest_window_ = shorter;
    }
    last_span_ = span;
}

uint32_t VsyncScenario::window_centihertz(uint64_t span) const
{
    AV_SCOPE("VsyncScenario::window_centihertz");
    if (span == 0u) return 0u;
    return static_cast<uint32_t>(uint64_t{window_blanks} * frequency_ * 100u / span);
}

uint32_t VsyncScenario::rate_centihertz() const
{
    AV_SCOPE("VsyncScenario::rate_centihertz");
    if (shortest_window_ > longest_window_) return 0u;
    const uint32_t fastest = window_centihertz(shortest_window_);
    const uint32_t slowest = window_centihertz(longest_window_);
    return off_refresh(fastest) >= off_refresh(slowest) ? fastest : slowest;
}

uint32_t VsyncScenario::caught_centihertz() const
{
    AV_SCOPE("VsyncScenario::caught_centihertz");
    const uint64_t elapsed = last_tick_ - first_tick_;
    if (blanks_ == 0u || elapsed == 0u) return 0u;
    return static_cast<uint32_t>(uint64_t{blanks_} * frequency_ * 100u / elapsed);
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
