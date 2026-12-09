#include "core/support/status.hpp"
#include "guest/kmt/pci_identity.hpp"
#include "guest/suite/adapter_scenario.hpp"
#include "guest/kmt/adapter_search.hpp"
#include "guest/kmt/avgpu_adapters.hpp"
#include "guest/suite/allocation_scenario.hpp"
#include "guest/suite/gpu_mapping_scenario.hpp"
#include "guest/suite/guest_report.hpp"
#include "guest/suite/guest_suite.hpp"
#include "guest/suite/host_visible_import_scenario.hpp"
#include "guest/suite/submission_scenario.hpp"
#include "guest/suite/timeout_scenario.hpp"
#include "guest/suite/transport_scenario.hpp"
#include "guest/suite/fence_stress_scenario.hpp"
#include "guest/suite/vsync_scenario.hpp"
#include "harness/platform/mock_platform.hpp"
#include "proto/escape/vblank_count_record.hpp"
#include "proto/pages/vblank_record.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/guest/mock_kmt.hpp"
#include "harness/guest/scripted_host.hpp"

#include <cstdio>
#include <cstring>

using av::AdapterScenario;
using av::AdapterSearch;
using av::AvgpuAdapters;
using av::AllocationScenario;
using av::FenceStressScenario;
using av::GpuMappingScenario;
using av::GuestReport;
using av::GuestSuite;
using av::HostVisibleImportScenario;
using av::MockKmt;
using av::PciIdentity;
using av::Status;
using av::SubmissionScenario;
using av::TimeoutScenario;
using av::TransportScenario;
using av::VsyncScenario;

namespace {
constexpr std::uint32_t device_removed = 0xC00E0102u;

const PciIdentity av_gpu(PciIdentity::virtio_vendor, AvgpuAdapters::virtio_gpu_device,
                      PciIdentity::virtio_vendor, AvgpuAdapters::av_subsystem);

bool has_line(const GuestReport &report, const char *line)
{
    return std::strstr(report.text(), line) != nullptr;
}

}

TEST(guest_suite, a_driver_that_does_everything_right_passes_every_step)
{ MockKmt kmt;
  kmt.add_adapter(PciIdentity(0x1414u, 0x008Cu, 0u, 0u), 3100u);
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.answer_waits(nullptr, 0u);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  GuestSuite suite(kmt, report, 0u);
  CHECK_EQ(suite.run(), 0u);
  CHECK(std::strcmp(report.text(),
                    "ok adapter.find\n"
                    "ok adapter.driver_version\n"
                    "ok allocation.adapter\n"
                    "ok allocation.device\n"
                    "ok allocation.create\n"
                    "ok allocation.refuse_hostile\n"
                    "ok allocation.teardown\n"
                    "ok mapping.adapter\n"
                    "ok mapping.device\n"
                    "ok mapping.allocation\n"
                    "ok mapping.paging_queue\n"
                    "ok mapping.map\n"
                    "ok mapping.teardown\n"
                    "ok submission.adapter\n"
                    "ok submission.device\n"
                    "ok submission.allocation\n"
                    "ok submission.paging_queue\n"
                    "ok submission.map\n"
                    "ok submission.context\n"
                    "ok submission.submit\n"
                    "ok submission.wait\n"
                    "ok submission.teardown\n"
                    "ok vsync.adapter\n"
                    "ok vsync.device\n"
                    "ok vsync.blanks\n"
                    "ok vsync.doubled 0\n"
                    "ok vsync.skipped 0\n"
                    "ok vsync.late 0\n"
                    "ok vsync.rate 6000\n"
                    "ok vsync.teardown\n"
                    "ok transport.adapter\n"
                    "ok transport.connection\n"
                    "ok transport.initialize\n"
                    "ok transport.nop 0\n"
                    "ok transport.latency 1000\n"
                    "ok transport.warm_nop 31\n"
                    "ok transport.warm_median 1000\n"
                    "ok transport.warm_fastest 1000\n"
                    "ok suite.close_adapter\n"
                    "avtest: 39 passed, 0 failed\n") == 0);
  CHECK_EQ(kmt.open_objects(), 0u);
  CHECK_EQ(kmt.misuses(), 0u);
  CHECK(report.invariants_hold()); }

TEST(guest_suite, the_host_loss_run_stops_at_a_host_that_draws_nothing)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.answer_waits(nullptr, 0u);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  GuestSuite suite(kmt, report, 0u);
  CHECK_EQ(suite.run_host_loss(), 1u);
  CHECK(has_line(report, "ok host_loss.initialize\n"));
  CHECK(has_line(report, "FAIL host_loss.drawn"));
  CHECK(!has_line(report, "host_loss.lose"));
  CHECK(has_line(report, "ok suite.close_adapter\n"));
  CHECK_EQ(kmt.open_objects(), 0u);
  CHECK_EQ(kmt.misuses(), 0u); }

TEST(guest_suite, without_the_adapter_every_scenario_fails_without_calling_d3dkmt)
{ MockKmt kmt;
  kmt.add_adapter(PciIdentity(0x1AF4u, 0x1050u, 0x1AF4u, 0x1100u), 1300u);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  GuestSuite suite(kmt, report, 0u);
  CHECK_EQ(suite.run(), 6u);
  CHECK(has_line(report, "FAIL adapter.find status=3"));
  CHECK(has_line(report, "FAIL allocation.adapter status=3"));
  CHECK(has_line(report, "FAIL mapping.adapter status=3"));
  CHECK(has_line(report, "FAIL submission.adapter status=3"));
  CHECK(has_line(report, "FAIL vsync.adapter status=3"));
  CHECK(has_line(report, "FAIL transport.adapter status=3"));
  CHECK(has_line(report, "ok suite.close_adapter"));
  CHECK_EQ(kmt.calls(MockKmt::Call::create_device), 0u);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(guest_suite, an_adapter_of_another_wddm_version_or_that_will_not_say_fails_that_step)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, 3100u);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  AdapterSearch search(kmt);
  AdapterScenario scenario(kmt, report, search);
  scenario.run();
  CHECK(has_line(report, "ok adapter.find"));
  CHECK(has_line(report, "FAIL adapter.driver_version status=6"));
  CHECK_STATUS(search.close(), Status::ok);
  kmt.fail_at(MockKmt::Call::query_driver_version, 1u, 0xC0000001u);
  scenario.run();
  CHECK(has_line(report, "FAIL adapter.driver_version status=7 code=0xC0000001"));
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(guest_suite, a_refusal_at_any_call_is_reported_and_leaves_nothing_open)
{ const MockKmt::Call calls[] = {
      MockKmt::Call::create_device, MockKmt::Call::create_allocation, MockKmt::Call::create_paging_queue,
      MockKmt::Call::make_resident, MockKmt::Call::map_gpu_virtual_address, MockKmt::Call::create_context,
      MockKmt::Call::submit, MockKmt::Call::wait_for_context, MockKmt::Call::destroy_context,
      MockKmt::Call::close_adapter};
  for (MockKmt::Call call : calls) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.fail_at(call, 1u, 0xC0000001u);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      { GuestSuite suite(kmt, report, 0u);
        CHECK(suite.run() != 0u);
        CHECK(has_line(report, "code=0xC0000001")); }
      CHECK(report.invariants_hold());
  } }

TEST(guest_suite, each_scenario_stops_at_its_first_failure_and_still_tears_down)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  AllocationScenario allocation(kmt, report, search);
  GpuMappingScenario mapping(kmt, report, search);
  SubmissionScenario submission(kmt, report, search);
  kmt.fail_at(MockKmt::Call::create_device, 1u, 0xC0000001u);
  allocation.run();
  kmt.fail_at(MockKmt::Call::create_device, 1u, 0xC0000001u);
  mapping.run();
  kmt.fail_at(MockKmt::Call::create_device, 1u, 0xC0000001u);
  submission.run();
  CHECK(!has_line(report, "allocation.create"));
  CHECK(!has_line(report, "mapping.allocation"));
  CHECK(!has_line(report, "submission.allocation"));
  CHECK(has_line(report, "ok allocation.teardown"));
  CHECK(has_line(report, "ok mapping.teardown"));
  CHECK(has_line(report, "ok submission.teardown"));
  kmt.fail_at(MockKmt::Call::create_paging_queue, 1u, 0xC0000001u);
  mapping.run();
  kmt.fail_at(MockKmt::Call::make_resident, 1u, 0xC0000001u);
  submission.run();
  kmt.fail_at(MockKmt::Call::create_context, 1u, 0xC0000001u);
  submission.run();
  kmt.fail_at(MockKmt::Call::submit, 1u, 0xC0000001u);
  submission.run();
  kmt.fail_at(MockKmt::Call::create_allocation, 1u, 0xC0000001u);
  mapping.run();
  kmt.fail_at(MockKmt::Call::create_allocation, 1u, 0xC0000001u);
  submission.run();
  kmt.fail_at(MockKmt::Call::create_paging_queue, 1u, 0xC0000001u);
  submission.run();
  kmt.fail_at(MockKmt::Call::make_resident, 1u, 0xC0000001u);
  mapping.run();
  CHECK_EQ(kmt.open_objects(), 1u);
  CHECK_EQ(kmt.misuses(), 0u);
  CHECK_STATUS(search.close(), Status::ok); }

TEST(vsync_scenario, judges_each_blank_the_driver_counted_and_the_rate_of_their_timestamps)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  VsyncScenario vsync(kmt, report, search);
  CHECK_EQ(vsync.rate_centihertz(), 0u);
  CHECK(!vsync.paced());
  vsync.run();
  CHECK(has_line(report, "ok vsync.device\nok vsync.blanks\nok vsync.doubled 0\nok vsync.skipped 0\nok vsync.late 0\n"
                         "ok vsync.rate 6000\nok vsync.teardown\n"));
  CHECK_EQ(vsync.rate_centihertz(), VsyncScenario::expected_hz * 100u);
  CHECK(vsync.paced());
  CHECK_EQ(kmt.calls(MockKmt::Call::wait_for_vertical_blank), VsyncScenario::counted_blanks + 1u);
  CHECK_EQ(kmt.calls(MockKmt::Call::escape), VsyncScenario::counted_blanks + 1u);
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u);
  CHECK_EQ(kmt.misuses(), 0u); }

TEST(vsync_scenario, a_display_more_than_five_percent_off_the_refresh_fails_the_rate)
{ const std::uint64_t rates[] = {25u, 120u, 50u, 56u, 57u, 63u, 64u};
  for (const std::uint64_t hertz : rates) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.set_blank_period(MockKmt::ticks_per_second / hertz);
      kmt.set_refresh_millihz(VsyncScenario::expected_hz * 1000u);
      AdapterSearch search(kmt);
      CHECK_STATUS(search.find_avgpu(0u), Status::ok);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      VsyncScenario vsync(kmt, report, search);
      vsync.run();
      const bool within = hertz == 57u || hertz == 63u;
      CHECK_EQ(has_line(report, "ok vsync.rate"), within);
      CHECK_EQ(vsync.paced(), within);
      CHECK_EQ(vsync.rate_centihertz(), static_cast<std::uint32_t>(hertz * 100u));
      CHECK(has_line(report, "ok vsync.doubled 0\nok vsync.skipped 0\nok vsync.late 0\n"));
      CHECK_STATUS(search.close(), Status::ok);
  } }

TEST(vsync_scenario, a_refused_or_timed_out_wait_stops_the_count)
{ const std::uint32_t codes[] = {0xC0000001u, 0xC00000B5u};
  for (const std::uint32_t code : codes) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.fail_at(MockKmt::Call::wait_for_vertical_blank, 5u, code);
      AdapterSearch search(kmt);
      CHECK_STATUS(search.find_avgpu(0u), Status::ok);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      VsyncScenario vsync(kmt, report, search);
      vsync.run();
      CHECK(has_line(report, "FAIL vsync.blanks"));
      CHECK(!has_line(report, "vsync.rate"));
      CHECK(!has_line(report, "vsync.doubled"));
      CHECK(has_line(report, "ok vsync.teardown"));
      CHECK_EQ(kmt.calls(MockKmt::Call::escape), 4u);
      CHECK_STATUS(search.close(), Status::ok);
      CHECK_EQ(kmt.open_objects(), 0u);
  } }

TEST(vsync_scenario, a_count_the_driver_refuses_stops_the_count)
{ const std::uint32_t refusals[] = {1u, 5u};
  for (const std::uint32_t refusal : refusals) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.fail_at(MockKmt::Call::escape, refusal, 0xC0000001u);
      AdapterSearch search(kmt);
      CHECK_STATUS(search.find_avgpu(0u), Status::ok);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      VsyncScenario vsync(kmt, report, search);
      vsync.run();
      CHECK(has_line(report, "FAIL vsync.blanks"));
      CHECK(!has_line(report, "vsync.rate"));
      CHECK_EQ(kmt.calls(MockKmt::Call::wait_for_vertical_blank), refusal);
      CHECK(has_line(report, "ok vsync.teardown"));
      CHECK_STATUS(search.close(), Status::ok);
  } }

TEST(vsync_scenario, without_a_device_it_counts_nothing)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.fail_at(MockKmt::Call::create_device, 1u, 0xC0000001u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  VsyncScenario vsync(kmt, report, search);
  vsync.run();
  CHECK(has_line(report, "FAIL vsync.device"));
  CHECK(!has_line(report, "vsync.blanks"));
  CHECK_EQ(kmt.calls(MockKmt::Call::wait_for_vertical_blank), 0u);
  CHECK_EQ(kmt.calls(MockKmt::Call::escape), 0u);
  CHECK_EQ(vsync.rate_centihertz(), 0u);
  CHECK_STATUS(search.close(), Status::ok); }

TEST(vsync_scenario, without_the_adapter_it_calls_nothing)
{ MockKmt kmt;
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  AdapterSearch search(kmt);
  VsyncScenario vsync(kmt, report, search);
  vsync.run();
  CHECK(has_line(report, "FAIL vsync.adapter"));
  CHECK_EQ(kmt.calls(MockKmt::Call::create_device), 0u); }

TEST(vsync_scenario, a_display_that_never_blanks_doubles_every_wait_and_has_no_rate)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.set_blank_period(0u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  VsyncScenario vsync(kmt, report, search);
  vsync.run();
  CHECK_EQ(vsync.rate_centihertz(), 0u);
  CHECK_EQ(vsync.doubled(), VsyncScenario::counted_blanks);
  CHECK(has_line(report, "FAIL vsync.doubled status=4 600\n"));
  CHECK(has_line(report, "ok vsync.skipped 0\n"));
  CHECK(has_line(report, "FAIL vsync.rate status=4 0\n"));
  CHECK_STATUS(search.close(), Status::ok); }

namespace {

class TimedBlanks final : public av::AdapterEscapes {
public:
    TimedBlanks(std::uint64_t period_ns, std::uint32_t stalled_at) : period_ns_(period_ns), stalled_at_(stalled_at), counts_(0u) {}

    std::uint32_t answer(std::uint8_t *data, std::uint32_t size) override
    {
        counts_++;
        const std::uint64_t at = (counts_ == stalled_at_ ? counts_ - 1u : counts_) * period_ns_;
        const av::VblankRecord blank(0u, counts_, at, VsyncScenario::expected_hz * 1000u);
        return av::VblankCountRecord().answered(blank, blank).encode(data, size) == Status::ok ? 0u : 1u;
    }

private:
    std::uint64_t period_ns_;
    std::uint32_t stalled_at_;
    std::uint32_t counts_;
};

struct TimedRun {
    std::uint32_t doubled;
    std::uint32_t skipped;
    std::uint32_t failed;
    std::uint32_t rate;
};

TimedRun run_timed(std::uint64_t period_ns, std::uint32_t stalled_at)
{
    MockKmt kmt;
    kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
    AdapterSearch search(kmt);
    CHECK_STATUS(search.find_avgpu(0u), Status::ok);
    TimedBlanks display(period_ns, stalled_at);
    kmt.answer_adapter_escapes(&display);
    av::MockPlatform report_memory;
    GuestReport report(report_memory);
    VsyncScenario vsync(kmt, report, search);
    vsync.run();
    CHECK_STATUS(search.close(), Status::ok);
    return TimedRun{vsync.doubled(), vsync.skipped(), report.failed(), vsync.rate_centihertz()};
}

}

TEST(vsync_scenario, blanks_that_carry_no_time_are_all_doubled_and_have_no_rate)
{ const TimedRun run = run_timed(0u, 0u);
  CHECK_EQ(run.doubled, VsyncScenario::counted_blanks);
  CHECK_EQ(run.skipped, 0u);
  CHECK_EQ(run.rate, 0u);
  CHECK_EQ(run.failed, 2u); }

TEST(vsync_scenario, a_blank_stamped_with_the_time_of_the_one_before_is_doubled_and_the_gap_after_it_skipped)
{ const TimedRun run = run_timed(1000000000u / VsyncScenario::expected_hz, VsyncScenario::counted_blanks / 2u);
  CHECK_EQ(run.doubled, 1u);
  CHECK_EQ(run.skipped, 1u);
  CHECK_EQ(run.rate, 6000u);
  CHECK_EQ(run.failed, 2u); }

TEST(vsync_scenario, a_display_that_skips_a_blank_fails_wherever_it_falls)
{ struct Case { std::uint32_t wait; std::uint32_t skipped; };
  const Case cases[] = {{1u, 0u}, {2u, 1u}, {VsyncScenario::counted_blanks / 2u, 1u}, {VsyncScenario::counted_blanks + 1u, 1u}};
  for (const Case &one : cases) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.skip_blank_at(one.wait);
      AdapterSearch search(kmt);
      CHECK_STATUS(search.find_avgpu(0u), Status::ok);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      VsyncScenario vsync(kmt, report, search);
      vsync.run();
      CHECK_EQ(vsync.skipped(), one.skipped);
      CHECK_EQ(has_line(report, "FAIL vsync.skipped status=4 1\n"), one.skipped == 1u);
      CHECK_EQ(vsync.late(), 0u);
      CHECK_EQ(vsync.doubled(), 0u);
      CHECK_EQ(vsync.rate_centihertz(), one.skipped == 1u ? 5990u : 6000u);
      CHECK(vsync.paced());
      CHECK_EQ(report.failed(), one.skipped);
      CHECK_STATUS(search.close(), Status::ok);
  } }

TEST(vsync_scenario, a_display_that_doubles_a_blank_fails_wherever_it_falls)
{ struct Case { std::uint32_t wait; std::uint32_t doubled; };
  const Case cases[] = {{1u, 0u}, {2u, 1u}, {VsyncScenario::counted_blanks / 2u, 1u}, {VsyncScenario::counted_blanks + 1u, 1u}};
  for (const Case &one : cases) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.double_blank_at(one.wait);
      AdapterSearch search(kmt);
      CHECK_STATUS(search.find_avgpu(0u), Status::ok);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      VsyncScenario vsync(kmt, report, search);
      vsync.run();
      CHECK_EQ(vsync.doubled(), one.doubled);
      CHECK_EQ(has_line(report, "FAIL vsync.doubled status=4 1\n"), one.doubled == 1u);
      CHECK_EQ(vsync.skipped(), 0u);
      CHECK_EQ(vsync.late(), 0u);
      CHECK_EQ(vsync.rate_centihertz(), one.doubled == 1u ? 6010u : 6000u);
      CHECK_EQ(report.failed(), one.doubled);
      CHECK_STATUS(search.close(), Status::ok);
  } }

TEST(vsync_scenario, a_wait_that_returns_for_the_blank_before_it_again_is_doubled_wherever_it_falls)
{ struct Case { std::uint32_t wait; std::uint32_t doubled; };
  const Case cases[] = {{1u, 0u}, {2u, 1u}, {VsyncScenario::counted_blanks / 2u, 1u}, {VsyncScenario::counted_blanks + 1u, 1u}};
  for (const Case &one : cases) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.repeat_blank_at(one.wait);
      AdapterSearch search(kmt);
      CHECK_STATUS(search.find_avgpu(0u), Status::ok);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      VsyncScenario vsync(kmt, report, search);
      vsync.run();
      CHECK_EQ(vsync.doubled(), one.doubled);
      CHECK_EQ(has_line(report, "FAIL vsync.doubled status=4 1\n"), one.doubled == 1u);
      CHECK_EQ(vsync.skipped(), 0u);
      CHECK_EQ(vsync.late(), 0u);
      CHECK_EQ(vsync.rate_centihertz(), 6000u);
      CHECK_STATUS(search.close(), Status::ok);
  } }

TEST(vsync_scenario, a_guest_late_by_more_than_a_frame_is_late_and_no_display_error)
{ struct Case { std::uint32_t every; std::uint32_t late; };
  const Case cases[] = {{1u, VsyncScenario::counted_blanks}, {2u, VsyncScenario::counted_blanks / 2u},
                        {VsyncScenario::counted_blanks / 2u, 2u}, {VsyncScenario::counted_blanks + 1u, 0u}};
  for (const Case &one : cases) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.blank_on_boundaries();
      kmt.slip_every(one.every, MockKmt::ticks_per_second / VsyncScenario::expected_hz * 3u / 2u);
      AdapterSearch search(kmt);
      CHECK_STATUS(search.find_avgpu(0u), Status::ok);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      VsyncScenario vsync(kmt, report, search);
      vsync.run();
      CHECK_EQ(vsync.late(), one.late);
      CHECK_EQ(vsync.skipped(), 0u);
      CHECK_EQ(vsync.doubled(), 0u);
      CHECK_EQ(vsync.rate_centihertz(), 6000u);
      CHECK(vsync.paced());
      CHECK_EQ(report.failed(), 0u);
      CHECK_STATUS(search.close(), Status::ok);
  } }

TEST(vsync_scenario, a_skip_inside_a_late_guests_interval_still_fails)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.blank_on_boundaries();
  kmt.slip_every(400u, MockKmt::ticks_per_second / VsyncScenario::expected_hz * 3u);
  kmt.skip_blank_at(401u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  VsyncScenario vsync(kmt, report, search);
  vsync.run();
  CHECK_EQ(vsync.skipped(), 1u);
  CHECK_EQ(vsync.late(), 3u);
  CHECK_EQ(vsync.doubled(), 0u);
  CHECK(has_line(report, "FAIL vsync.skipped status=4 1\nok vsync.late 3\n"));
  CHECK_EQ(report.failed(), 1u);
  CHECK_STATUS(search.close(), Status::ok); }

TEST(vsync_scenario, a_refusal_at_the_first_blank_counts_none)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.fail_at(MockKmt::Call::wait_for_vertical_blank, 1u, 0xC0000001u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  VsyncScenario vsync(kmt, report, search);
  vsync.run();
  CHECK(has_line(report, "FAIL vsync.blanks"));
  CHECK_EQ(vsync.rate_centihertz(), 0u);
  CHECK_EQ(kmt.calls(MockKmt::Call::wait_for_vertical_blank), 1u);
  CHECK_EQ(kmt.calls(MockKmt::Call::escape), 0u);
  CHECK_STATUS(search.close(), Status::ok); }

TEST(fence_stress_scenario, runs_until_its_seconds_are_spent_and_reports_what_it_saw)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.spend_on_wait(MockKmt::ticks_per_second / 100u);
  kmt.set_blank_period(0u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  FenceStressScenario stress(kmt, report, search, 2u);
  stress.run();
  CHECK(has_line(report, "ok stress.context"));
  CHECK(has_line(report, "ok stress.fences 200\n"));
  CHECK(has_line(report, "ok stress.worst_wait_us 10000\nok stress.waits 3\nok stress.blanks 0\nok stress.spanned_us 2000000\n"));
  CHECK(has_line(report, "ok stress.teardown"));
  CHECK_EQ(stress.completed(), 200u);
  CHECK_EQ(kmt.calls(MockKmt::Call::wait_for_vertical_blank),
           200u / av::FenceStressScenario::fences_per_blank);
  CHECK_EQ(stress.worst_wait_microseconds(), 10000u);
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u);
  CHECK_EQ(kmt.misuses(), 0u); }

TEST(fence_stress_scenario, counts_the_blanks_the_display_drew_while_the_fences_ran)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.spend_on_wait(MockKmt::ticks_per_second / 100u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  FenceStressScenario stress(kmt, report, search, 2u);
  const std::uint64_t period = MockKmt::ticks_per_second / 60u;
  const std::uint64_t before = kmt.clock() / period;
  stress.run();
  const std::uint64_t blanks = kmt.clock() / period - before;
  CHECK(blanks >= 120u && blanks <= 122u);
  char line[64];
  std::snprintf(line, sizeof line, "ok stress.blanks %u\n", static_cast<unsigned>(blanks));
  CHECK(has_line(report, line));
  std::snprintf(line, sizeof line, "ok stress.waits %u\n", kmt.calls(MockKmt::Call::wait_for_vertical_blank));
  CHECK(has_line(report, line));
  const char *const spanned_line = std::strstr(report.text(), "ok stress.spanned_us ");
  unsigned long long spanned = 0u;
  CHECK(spanned_line != nullptr && std::sscanf(spanned_line, "ok stress.spanned_us %llu", &spanned) == 1);
  CHECK(spanned > 2000000u);
  CHECK(blanks >= spanned * 60u / 1000000u && blanks <= (spanned * 60u + 999999u) / 1000000u);
  CHECK_EQ(report.failed(), 0u);
  CHECK_STATUS(search.close(), Status::ok); }

TEST(fence_stress_scenario, a_count_the_driver_refuses_fails_the_blanks_and_not_the_fences)
{ const std::uint32_t refusals[] = {1u, 2u};
  for (const std::uint32_t refusal : refusals) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.spend_on_wait(MockKmt::ticks_per_second / 100u);
      kmt.set_blank_period(0u);
      kmt.fail_at(MockKmt::Call::escape, refusal, 0xC0000001u);
      AdapterSearch search(kmt);
      CHECK_STATUS(search.find_avgpu(0u), Status::ok);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      FenceStressScenario stress(kmt, report, search, 2u);
      stress.run();
      CHECK(has_line(report, "ok stress.fences 200\n"));
      CHECK(has_line(report, "FAIL stress.blanks"));
      CHECK_EQ(kmt.calls(MockKmt::Call::escape), refusal);
      CHECK_EQ(report.failed(), 1u);
      CHECK_STATUS(search.close(), Status::ok);
  } }

TEST(fence_stress_scenario, no_seconds_is_no_run)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  FenceStressScenario stress(kmt, report, search, 0u);
  stress.run();
  CHECK_EQ(report.length(), 0u);
  CHECK_EQ(stress.completed(), 0u);
  CHECK_EQ(kmt.calls(MockKmt::Call::submit), 0u);
  CHECK_STATUS(search.close(), Status::ok); }

TEST(fence_stress_scenario, without_an_adapter_it_asks_the_driver_for_nothing)
{ MockKmt kmt;
  AdapterSearch search(kmt);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  FenceStressScenario stress(kmt, report, search, 2u);
  stress.run();
  CHECK(has_line(report, "FAIL stress.adapter"));
  CHECK_EQ(kmt.calls(MockKmt::Call::create_device), 0u);
  CHECK_EQ(stress.completed(), 0u); }

TEST(fence_stress_scenario, a_device_that_will_not_open_stops_the_run_at_once)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.fail_at(MockKmt::Call::create_device, 1u, 0xC0000017u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  FenceStressScenario stress(kmt, report, search, 2u);
  stress.run();
  CHECK(has_line(report, "FAIL stress.device"));
  CHECK(!has_line(report, "stress.allocation"));
  CHECK(!has_line(report, "stress.fences"));
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(fence_stress_scenario, a_setup_that_fails_never_reaches_the_fences)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.fail_at(MockKmt::Call::create_context, 1u, 0xC0000017u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  FenceStressScenario stress(kmt, report, search, 2u);
  stress.run();
  CHECK(has_line(report, "FAIL stress.context"));
  CHECK(!has_line(report, "stress.fences"));
  CHECK_EQ(stress.completed(), 0u);
  CHECK_EQ(stress.worst_wait_microseconds(), 0u);
  CHECK_EQ(kmt.calls(MockKmt::Call::submit), 0u);
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(fence_stress_scenario, a_submission_that_fails_stops_the_run)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.spend_on_wait(MockKmt::ticks_per_second / 100u);
  kmt.set_blank_period(0u);
  kmt.fail_at(MockKmt::Call::submit, 3u, 0xC0000001u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  FenceStressScenario stress(kmt, report, search, 2u);
  stress.run();
  CHECK(has_line(report, "FAIL stress.fences"));
  CHECK_EQ(stress.completed(), 2u);
  CHECK_EQ(kmt.calls(MockKmt::Call::wait_for_context), 2u);
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(fence_stress_scenario, a_blank_that_never_comes_ends_the_run)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.spend_on_wait(MockKmt::ticks_per_second / 100u);
  kmt.set_blank_period(0u);
  kmt.fail_at(MockKmt::Call::wait_for_vertical_blank, 1u, 0xC0000001u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  FenceStressScenario stress(kmt, report, search, 2u);
  stress.run();
  CHECK(has_line(report, "FAIL stress.fences"));
  CHECK_EQ(stress.completed(), av::FenceStressScenario::fences_per_blank);
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(fence_stress_scenario, a_wait_that_fails_stops_the_run_and_is_reported)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.spend_on_wait(MockKmt::ticks_per_second / 100u);
  kmt.fail_at(MockKmt::Call::wait_for_context, 4u, 0xC0000001u);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  FenceStressScenario stress(kmt, report, search, 2u);
  stress.run();
  CHECK(has_line(report, "FAIL stress.fences"));
  CHECK_EQ(stress.completed(), 3u);
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(timeout_scenario, the_held_context_is_lost_and_the_other_completes)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.fail_at(MockKmt::Call::wait_for_context, 1u, device_removed);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  TimeoutScenario timeout(kmt, report, search);
  timeout.run();
  CHECK(has_line(report, "ok timeout.held_lost"));
  CHECK(has_line(report, "ok timeout.other_completed"));
  CHECK(has_line(report, "ok timeout.held_set_up"));
  CHECK(has_line(report, "ok timeout.other_set_up"));
  CHECK_EQ(kmt.calls(MockKmt::Call::submit), 2u);
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u);
  CHECK_EQ(kmt.misuses(), 0u); }

TEST(timeout_scenario, a_held_context_that_completes_fails_the_run)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  TimeoutScenario timeout(kmt, report, search);
  timeout.run();
  CHECK(has_line(report, "FAIL timeout.held_lost"));
  CHECK(has_line(report, "ok timeout.other_completed"));
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(timeout_scenario, the_other_context_being_lost_fails_the_run)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.fail_at(MockKmt::Call::wait_for_context, 2u, device_removed);
  AdapterSearch search(kmt);
  CHECK_STATUS(search.find_avgpu(0u), Status::ok);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  TimeoutScenario timeout(kmt, report, search);
  timeout.run();
  CHECK(has_line(report, "FAIL timeout.other_completed"));
  CHECK_STATUS(search.close(), Status::ok);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(guest_suite, the_timeout_run_is_the_timeout_scenario_and_the_adapter)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.fail_at(MockKmt::Call::wait_for_context, 1u, device_removed);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  GuestSuite suite(kmt, report, 0u);
  CHECK_EQ(suite.run_timeout(), 0u);
  CHECK(has_line(report, "ok adapter.find"));
  CHECK(has_line(report, "ok timeout.held_lost"));
  CHECK(std::strstr(report.text(), "allocation.") == nullptr);
  CHECK(std::strstr(report.text(), "submission.") == nullptr);
  CHECK_EQ(kmt.open_objects(), 0u); }

TEST(timeout_scenario, without_the_adapter_it_reports_and_stops)
{ MockKmt kmt;
  AdapterSearch search(kmt);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  TimeoutScenario timeout(kmt, report, search);
  timeout.run();
  CHECK(has_line(report, "FAIL timeout.adapter"));
  CHECK_EQ(kmt.calls(MockKmt::Call::create_device), 0u); }

TEST(timeout_scenario, a_setup_that_fails_stops_the_run_where_it_failed)
{ const struct { MockKmt::Call call; std::uint32_t nth; const char *line; } cases[] = {
      {MockKmt::Call::create_device, 1u, "FAIL timeout.held_set_up"},
      {MockKmt::Call::create_device, 2u, "FAIL timeout.other_set_up"},
      {MockKmt::Call::submit, 1u, "FAIL timeout.held_submit"},
      {MockKmt::Call::submit, 2u, "FAIL timeout.other_submit"},
  };
  for (const auto &one : cases) {
      MockKmt kmt;
      kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
      kmt.fail_at(one.call, one.nth, 0xC0000001u);
      AdapterSearch search(kmt);
      CHECK_STATUS(search.find_avgpu(0u), Status::ok);
      av::MockPlatform report_memory;
      GuestReport report(report_memory);
      TimeoutScenario timeout(kmt, report, search);
      timeout.run();
      CHECK(has_line(report, one.line));
      CHECK(!has_line(report, "timeout.held_lost"));
      CHECK_STATUS(search.close(), Status::ok);
      CHECK_EQ(kmt.open_objects(), 0u);
  } }

TEST(guest_suite_run_av, runs_only_the_av_scenarios_in_order_and_closes_the_adapter)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.allow_hardware_scheduling();
  kmt.open_host_window(2u * HostVisibleImportScenario::chunk_bytes);
  av::ScriptedHost host(kmt);
  host.transport_run();
  host.submit_run();
  host.vulkan_run();
  host.opencl_run();
  host.host_visible_import_run();
  host.transport_run();
  host.healthy_context();
  const std::uint32_t before_import = av::ScriptedHost::transport_waits + av::ScriptedHost::submit_waits +
                                     av::ScriptedHost::vulkan_waits + av::ScriptedHost::opencl_waits;
  kmt.play_at_wait(before_import + av::ScriptedHost::host_visible_import_copy_wait, [](void *played) {
      MockKmt &mock = *static_cast<MockKmt *>(played);
      std::memcpy(mock.window_chunk_memory(MockKmt::first_window_resource + 1u),
                  mock.window_chunk_memory(MockKmt::first_window_resource), HostVisibleImportScenario::copy_bytes);
  }, &kmt);
  const std::uint32_t before_fault = before_import + av::ScriptedHost::host_visible_import_waits +
                                     av::ScriptedHost::transport_waits + av::ScriptedHost::isolation_waits_before_fault;
  kmt.withhold_answer_at(before_fault + 1u);
  host.healthy_context();
  host.nop();
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  GuestSuite suite(kmt, report, 0u);
  const std::uint32_t failed = suite.run_av();
  CHECK_EQ(failed, 0u);
  const char *const order[] = {"ok adapter.find\n", "ok transport.nop 0\n", "ok submit.kernel_ns 0\n", "ok vulkan.bind\n",
                               "ok opencl.sum 64\n", "ok import.copied 1048576\n", "ok import.release\n",
                               "ok opengl.nop 0\n", "ok isolation.relink\n",
                               "ok suite.close_adapter\n", "avtest: 85 passed, 0 failed\n"};
  const char *at = report.text();
  for (const char *line : order) {
      const char *const found = std::strstr(at, line);
      CHECK(found != nullptr);
      if (found != nullptr) at = found;
  }
  CHECK(std::strstr(report.text(), "allocation.") == nullptr);
  CHECK(std::strstr(report.text(), "vsync.") == nullptr);
  CHECK_EQ(kmt.queued_answers(), 0u);
  CHECK_EQ(kmt.open_objects(), 0u);
  CHECK_EQ(kmt.misuses(), 0u); }

TEST(guest_suite_run_av, without_the_adapter_every_av_scenario_fails_at_its_first_step)
{ MockKmt kmt;
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  GuestSuite suite(kmt, report, 0u);
  CHECK_EQ(suite.run_av(), 8u);
  const char *const lines[] = {"FAIL adapter.find", "FAIL transport.adapter status=3",
                               "FAIL vulkan.adapter status=3", "FAIL opencl.adapter status=3",
                               "FAIL import.adapter status=3", "FAIL opengl.adapter status=3",
                               "FAIL isolation.adapter status=3",
                               "FAIL submit.adapter status=3"};
  for (const char *line : lines) CHECK(std::strstr(report.text(), line) != nullptr);
  CHECK_EQ(kmt.calls(MockKmt::Call::create_device), 0u); }

TEST(guest_suite_run_round_trip, measures_answered_no_ops_on_the_adapter_it_names)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.set_adapter_luid(0u, 0x1234u);
  kmt.answer_waits(nullptr, 0u);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  GuestSuite suite(kmt, report, 0u);
  CHECK_EQ(suite.run_round_trip(), 0u);
  CHECK(has_line(report, "ok adapter.find\n"));
  CHECK(has_line(report, "ok trip.adapter_luid 4660\n"));
  CHECK(has_line(report, "ok submit.trip_median_ns"));
  CHECK(has_line(report, "ok suite.close_adapter\n"));
  CHECK(!has_line(report, "allocation."));
  CHECK(!has_line(report, "vsync."));
  CHECK_EQ(kmt.open_objects(), 0u);
  CHECK_EQ(kmt.misuses(), 0u); }

TEST(guest_suite_run_round_trip, a_failed_no_op_is_counted_among_the_failures)
{ MockKmt kmt;
  kmt.add_adapter(av_gpu, AdapterScenario::wddm_3_2);
  kmt.answer_waits(nullptr, 0u);
  kmt.fail_at(MockKmt::Call::wait_for_context, 1u, 0xC0000001u);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  GuestSuite suite(kmt, report, 0u);
  CHECK_EQ(suite.run_round_trip(), 1u);
  CHECK(has_line(report, "FAIL submit.warm"));
  CHECK_EQ(kmt.open_objects(), 0u); }
