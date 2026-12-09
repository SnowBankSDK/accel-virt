#include "core/support/status.hpp"
#include "guest/kmt/adapter_search.hpp"
#include "guest/suite/guest_report.hpp"
#include "guest/suite/guest_suite.hpp"
#include "guest/suite/guest_session.hpp"
#include "guest/suite/vsync_scenario.hpp"
#include "harness/platform/mock_platform.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/fullstack/full_stack_rig.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using av::AdapterSearch;
using av::FullStackRig;
using av::GuestReport;
using av::GuestSuite;
using av::Status;
using av::GuestSession;
using av::VsyncScenario;

namespace {
bool reported(const GuestReport &report, const char *line)
{
    const std::size_t length = std::strlen(line);
    for (const char *at = std::strstr(report.text(), line); at != nullptr; at = std::strstr(at + 1, line)) {
        const bool starts = at == report.text() || at[-1] == '\n';
        if (starts && (at[length] == '\n' || at[length] == '\0')) return true;
    }
    return false;
}

std::uint64_t measured(const GuestReport &report, const char *name)
{
    char prefix[64];
    std::snprintf(prefix, sizeof prefix, "\nok %s ", name);
    const char *const at = std::strstr(report.text(), prefix);
    return at == nullptr ? 0u : std::strtoull(at + std::strlen(prefix), nullptr, 10);
}

void print(const GuestReport &report)
{
    std::fwrite(report.text(), 1u, report.length(), stderr);
}

constexpr std::uint64_t late_by_two_and_a_half_blanks_ns = 1000000000u / VsyncScenario::expected_hz * 5u / 2u;

class VsyncRun {
public:
    explicit VsyncRun(FullStackRig &rig) : search_(rig.kmt()), report_(memory_), vsync_(rig.kmt(), report_, search_)
    {
        CHECK_STATUS(search_.find_avgpu(0u), Status::ok);
    }
    ~VsyncRun() { CHECK_STATUS(search_.close(), Status::ok); }
    VsyncRun(const VsyncRun &) = delete;
    VsyncRun &operator=(const VsyncRun &) = delete;

    VsyncScenario     &run()
    {
        vsync_.run();
        return vsync_;
    }
    const GuestReport &report() const { return report_; }

private:
    AdapterSearch    search_;
    av::MockPlatform memory_;
    GuestReport      report_;
    VsyncScenario    vsync_;
};

}

TEST(fullstack_suite, the_in_guest_suite_passes_over_the_real_driver)
{ FullStackRig rig;
  CHECK_EQ(rig.started(), 0);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  std::uint32_t failed = 0u;
  { GuestSuite suite(rig.kmt(), report, 0u);
    failed = suite.run(); }
  if (failed != 0u) print(report);
  CHECK_EQ(failed, 0u);
  CHECK_EQ(report.passed(), 39u);
  CHECK(reported(report, "avtest: 39 passed, 0 failed"));
  CHECK(reported(report, "ok adapter.driver_version"));
  CHECK(reported(report, "ok allocation.refuse_hostile"));
  CHECK(reported(report, "ok mapping.map"));
  CHECK(reported(report, "ok submission.wait"));
  CHECK(measured(report, "vsync.rate") >= 5995u && measured(report, "vsync.rate") <= 6005u);
  CHECK(reported(report, "ok vsync.doubled 0"));
  CHECK(reported(report, "ok vsync.skipped 0"));
  CHECK(std::strstr(report.text(), "\nok vsync.late ") != nullptr);
  CHECK(reported(report, "ok transport.nop 0"));
  CHECK(std::strstr(report.text(), "\nok transport.latency ") != nullptr);
  CHECK(std::strstr(report.text(), "\nok transport.warm_nop ") != nullptr);
  CHECK_EQ(rig.device().executor().executed(), 0u);
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_suite, a_wait_that_returns_for_the_blank_it_already_saw_fails_as_doubled)
{ FullStackRig rig;
  CHECK_EQ(rig.started(), 0);
  rig.kmt().repeat_blank_at(VsyncScenario::counted_blanks / 2u);
  VsyncRun run(rig);
  const VsyncScenario &vsync = run.run();
  CHECK_EQ(vsync.doubled(), 1u);
  CHECK(reported(run.report(), "FAIL vsync.doubled status=4 1"));
  CHECK_EQ(vsync.skipped(), 0u);
  CHECK(vsync.paced());
  CHECK_EQ(run.report().failed(), 1u); }

TEST(fullstack_suite, a_display_that_skips_a_blank_fails_as_skipped_with_vsync_off_or_kept_on)
{ for (const bool kept_on : {false, true}) {
      FullStackRig rig;
      CHECK_EQ(rig.started(), 0);
      if (kept_on) rig.kmt().keep_vsync_on();
      rig.kmt().skip_blank_at(VsyncScenario::counted_blanks / 2u);
      VsyncRun run(rig);
      const VsyncScenario &vsync = run.run();
      CHECK_EQ(vsync.skipped(), 1u);
      CHECK(reported(run.report(), "FAIL vsync.skipped status=4 1"));
      CHECK_EQ(vsync.doubled(), 0u);
      CHECK(vsync.paced());
      CHECK_EQ(run.report().failed(), 1u);
  } }

TEST(fullstack_suite, a_guest_late_by_frames_is_reported_late_and_passes_with_vsync_off_or_kept_on)
{ for (const bool kept_on : {false, true}) {
      FullStackRig rig;
      CHECK_EQ(rig.started(), 0);
      if (kept_on) rig.kmt().keep_vsync_on();
      rig.kmt().be_late_at(VsyncScenario::counted_blanks / 2u, late_by_two_and_a_half_blanks_ns);
      VsyncRun run(rig);
      const VsyncScenario &vsync = run.run();
      CHECK(vsync.late() >= 2u);
      CHECK_EQ(vsync.skipped(), 0u);
      CHECK_EQ(vsync.doubled(), 0u);
      CHECK(vsync.paced());
      CHECK_EQ(run.report().failed(), 0u);
  } }

TEST(fullstack_suite, a_display_skip_in_the_blanks_a_late_guest_missed_still_fails_as_skipped)
{ for (const bool kept_on : {false, true}) {
      FullStackRig rig;
      CHECK_EQ(rig.started(), 0);
      if (kept_on) rig.kmt().keep_vsync_on();
      rig.kmt().be_late_at(VsyncScenario::counted_blanks / 2u, late_by_two_and_a_half_blanks_ns);
      rig.kmt().skip_blank_at(VsyncScenario::counted_blanks / 2u);
      VsyncRun run(rig);
      const VsyncScenario &vsync = run.run();
      CHECK_EQ(vsync.skipped(), 1u);
      CHECK(reported(run.report(), "FAIL vsync.skipped status=4 1"));
      CHECK(vsync.late() >= 2u);
      CHECK_EQ(vsync.doubled(), 0u);
      CHECK_EQ(run.report().failed(), 1u);
  } }

TEST(fullstack_suite, a_clock_page_caught_mid_write_is_counted_again_and_passes)
{ FullStackRig rig;
  CHECK_EQ(rig.started(), 0);
  rig.kmt().hold_clock_page(GuestSession::most_count_reads - 1u);
  VsyncRun run(rig);
  const VsyncScenario &vsync = run.run();
  CHECK_EQ(vsync.skipped(), 0u);
  CHECK_EQ(vsync.doubled(), 0u);
  CHECK(vsync.paced());
  CHECK_EQ(run.report().failed(), 0u); }

TEST(fullstack_suite, a_clock_page_held_mid_write_past_the_bound_fails_the_count_as_a_conflict)
{ FullStackRig rig;
  CHECK_EQ(rig.started(), 0);
  rig.kmt().hold_clock_page(GuestSession::most_count_reads);
  VsyncRun run(rig);
  const VsyncScenario &vsync = run.run();
  CHECK(std::strstr(run.report().text(), "\nFAIL vsync.blanks status=4") != nullptr);
  CHECK_EQ(vsync.rate_centihertz(), 0u);
  CHECK_EQ(run.report().failed(), 1u); }

TEST(fullstack_suite, a_display_at_another_rate_than_the_guest_expects_fails_the_vsync_rate)
{ FullStackRig rig;
  CHECK_EQ(rig.started(), 0);
  CHECK_STATUS(rig.device().device().set_refresh(50000u), Status::ok);
  VsyncRun run(rig);
  const VsyncScenario &vsync = run.run();
  CHECK(!vsync.paced());
  CHECK(vsync.rate_centihertz() >= 4995u && vsync.rate_centihertz() <= 5005u);
  CHECK(std::strstr(run.report().text(), "\nFAIL vsync.rate ") != nullptr);
  CHECK_EQ(vsync.doubled(), 0u);
  CHECK_EQ(vsync.skipped(), 0u);
  CHECK_EQ(run.report().failed(), 1u); }

TEST(fullstack_suite, the_fence_stress_run_completes_every_fence_it_submits)
{ FullStackRig rig;
  CHECK_EQ(rig.started(), 0);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  std::uint32_t failed = 0u;
  { GuestSuite suite(rig.kmt(), report, 1u);
    failed = suite.run(); }
  if (failed != 0u) print(report);
  CHECK_EQ(failed, 0u);
  const std::uint64_t blanks = measured(report, "stress.blanks");
  const std::uint64_t spanned = measured(report, "stress.spanned_us");
  const std::uint64_t waits = measured(report, "stress.waits");
  const std::uint64_t fences = measured(report, "stress.fences");
  CHECK(spanned >= 1000000u);
  CHECK(blanks + 1u >= spanned * 60u / 1000000u && blanks <= (spanned * 60u + 999999u) / 1000000u + 1u);
  CHECK(fences >= waits * 64u && fences < (waits + 1u) * 64u); }

TEST(fullstack_suite, the_timeout_run_fails_only_where_the_rig_has_no_tdr)
{ FullStackRig rig;
  CHECK_EQ(rig.started(), 0);
  av::MockPlatform report_memory;
  GuestReport report(report_memory);
  std::uint32_t failed = 0u;
  { GuestSuite suite(rig.kmt(), report, 0u);
    failed = suite.run_timeout(); }
  CHECK_EQ(failed, 1u);
  CHECK_EQ(report.passed(), 11u);
  CHECK(reported(report, "FAIL timeout.held_lost status=0 code=0x00000000"));
  CHECK(reported(report, "ok timeout.other_completed")); }
