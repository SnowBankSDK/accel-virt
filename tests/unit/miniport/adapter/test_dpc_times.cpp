#include "miniport/adapter/dpc_times.hpp"
#include "core/trace/state_writer.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "harness/platform/violation.hpp"

#include <cstring>

using av::DpcTimes;
using av::Irql;
using av::MockPlatform;
using av::StateWriter;
using av::Violation;

TEST(dpc_times, a_run_counts_what_it_waited_and_what_it_took_and_keeps_the_worst_of_each)
{ MockPlatform platform;
  DpcTimes times(platform);
  char text[512];
  StateWriter none(text, sizeof text);
  times.report(none);
  CHECK(std::strcmp(none.dump(), "dpc_times/0 runs=0 waited=0 waited_worst=0 waited_over_a_millisecond=0 took=0 took_worst=0"
                                 " took_over_a_millisecond=0") == 0);
  platform.set_irql(Irql::dispatch);
  times.ran(100u, 130u, 180u);
  times.ran(200u, 10201u, 20202u);
  times.ran(30000u, 30010u, 30030u);
  times.ran(40000u, 50000u, 60000u);
  platform.set_irql(Irql::passive);
  StateWriter some(text, sizeof text);
  times.report(some);
  CHECK(std::strcmp(some.dump(), "dpc_times/0 runs=4 waited=20041 waited_worst=10001 waited_over_a_millisecond=1"
                                 " took=20071 took_worst=10001 took_over_a_millisecond=1") == 0); }

TEST(dpc_times, a_clock_that_did_not_move_forward_counts_nothing)
{ MockPlatform platform;
  DpcTimes times(platform);
  times.ran(500u, 400u, 300u);
  char text[512];
  StateWriter writer(text, sizeof text);
  times.report(writer);
  CHECK(std::strcmp(writer.dump(), "dpc_times/0 runs=1 waited=0 waited_worst=0 waited_over_a_millisecond=0 took=0 took_worst=0"
                                   " took_over_a_millisecond=0") == 0); }

TEST(dpc_times, are_counted_and_read_at_dispatch_level_at_most)
{ MockPlatform platform;
  DpcTimes times(platform);
  platform.set_irql(Irql::isr);
  char text[64];
  StateWriter writer(text, sizeof text);
  times.ran(0u, 0u, 0u);
  CHECK(platform.claim(Violation::irql_ceiling));
  times.report(writer);
  CHECK(platform.claim(Violation::irql_ceiling));
  CHECK(!platform.claim(Violation::irql_ceiling)); }
