#include "guest/suite/fence_stress_scenario.hpp"

#include "core/trace/function_scope.hpp"
#include "guest/kmt/kmt.hpp"
#include "guest/kmt/adapter_search.hpp"
#include "guest/suite/client_descriptor.hpp"
#include "guest/suite/guest_session.hpp"
#include "proto/escape/vblank_count_record.hpp"

namespace av {

namespace {

constexpr uint64_t command_buffer_bytes = 4096u;
constexpr uint64_t command_bytes = 64u;

}

FenceStressScenario::FenceStressScenario(Kmt &kmt, GuestReport &report, const AdapterSearch &search,
                                         uint32_t seconds)
    : kmt_(kmt), search_(search), steps_(kmt, report, "stress"), seconds_(seconds), completed_(0u), waits_(0u), blanks_(0u),
      spanned_(0u), worst_(0u), frequency_(0u)
      {
          AV_SCOPE("FenceStressScenario::FenceStressScenario");
      }

void FenceStressScenario::run()
{
    AV_SCOPE("FenceStressScenario::run");
    if (seconds_ == 0u) return;
    if (steps_.check("adapter", search_.found() ? Status::ok : Status::not_found) != Status::ok) return;
    GuestSession           session(kmt_, search_.adapter());
    const ClientDescriptor descriptor(command_buffer_bytes);
    uint32_t               index = 0u;
    uint64_t               address = 0u;
    Status                 status = steps_.check("device", session.open_device());
    if (status == Status::ok)
        status = steps_.check("allocation", session.allocate(descriptor.bytes(), descriptor.size(), index));
    if (status == Status::ok) status = steps_.check("paging_queue", session.open_paging_queue());
    if (status == Status::ok) status = steps_.check("map", session.map(index, descriptor.pages(), address));
    if (status == Status::ok) status = steps_.check("context", session.open_context());
    if (status == Status::ok) status = measure(session, address);
    steps_.check_teardown(session);
}

Status FenceStressScenario::measure(GuestSession &session, uint64_t address)
{
    AV_SCOPE("FenceStressScenario::measure");
    // The display's own blank count over the stressed interval, not the waits the guest's clock let it make, says
    // whether the blanks went on while the fences ran. The run ends after the wait that crossed its deadline, which a
    // loaded guest can finish well past it, so the interval the count spans is reported beside it.
    VblankCountRecord before;
    VblankCountRecord after;
    const uint64_t    opened = kmt_.performance_counter(frequency_);
    Status            counted = session.count_blanks(before);
    const Status      ran = stress(session, address);
    const uint64_t    closed = kmt_.performance_counter(frequency_);
    if (counted == Status::ok) counted = session.count_blanks(after);
    if (counted == Status::ok) blanks_ = static_cast<uint32_t>(after.newest() - before.newest());
    spanned_ = closed - opened;
    const Status status = steps_.check_measured("fences", ran, completed_);
    static_cast<void>(steps_.check_measured("worst_wait_us", Status::ok,
                                            static_cast<uint32_t>(worst_wait_microseconds())));
    static_cast<void>(steps_.check_measured("waits", Status::ok, waits_));
    static_cast<void>(steps_.check_measured("blanks", counted, blanks_));
    static_cast<void>(steps_.check_measured("spanned_us", Status::ok, static_cast<uint32_t>(microseconds(spanned_))));
    return status;
}

Status FenceStressScenario::stress(GuestSession &session, uint64_t address)
{
    AV_SCOPE("FenceStressScenario::stress");
    const uint64_t started = kmt_.performance_counter(frequency_);
    const uint64_t deadline = started + uint64_t{seconds_} * frequency_;
    uint64_t       previous = started;
    Status         status = Status::ok;
    while (status == Status::ok && previous < deadline) {
        status = session.submit(address, command_bytes);
        if (status != Status::ok) break;
        status = session.wait();
        if (status != Status::ok) break;
        const uint64_t now = kmt_.performance_counter(frequency_);
        const uint64_t waited = now - previous;
        if (waited > worst_) worst_ = waited;
        previous = now;
        completed_++;
        if (completed_ % fences_per_blank != 0u) continue;
        status = session.await_vertical_blank(0u);
        waits_++;
        previous = kmt_.performance_counter(frequency_);
    }
    return status;
}

uint32_t FenceStressScenario::completed() const
{
    AV_SCOPE("FenceStressScenario::completed");
    return completed_;
}

uint64_t FenceStressScenario::worst_wait_microseconds() const
{
    AV_SCOPE("FenceStressScenario::worst_wait_microseconds");
    return microseconds(worst_);
}

uint64_t FenceStressScenario::microseconds(uint64_t ticks) const
{
    AV_SCOPE("FenceStressScenario::microseconds");
    if (frequency_ == 0u) return 0u;
    return ticks * microseconds_per_second / frequency_;
}

}
