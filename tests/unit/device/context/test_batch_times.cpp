#include "device/context/batch_times.hpp"
#include "core/trace/state_writer.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstring>

using av::BatchTimes;

TEST(batch_times, reports_nothing_before_a_batch_was_timed)
{ BatchTimes times;
  char bytes[256];
  av::StateWriter writer(bytes, sizeof bytes);
  times.report(writer);
  CHECK(std::strcmp(writer.dump(), "") == 0); }

TEST(batch_times, counts_each_phase_with_its_total_its_worst_and_how_many_ran_over_one_and_three_milliseconds)
{ BatchTimes times;
  times.took(BatchTimes::Phase::running, 500000u);
  times.took(BatchTimes::Phase::running, 1500000u);
  times.took(BatchTimes::Phase::running, 4000000u);
  times.took(BatchTimes::Phase::gpu, 2000000u);
  char bytes[512];
  av::StateWriter writer(bytes, sizeof bytes);
  times.report(writer);
  CHECK(std::strcmp(writer.dump(),
                    "running/0 timed=3 total_microseconds=6000 worst_microseconds=4000 over_one_millisecond=2"
                    " over_three_milliseconds=1\n"
                    "gpu/0 timed=1 total_microseconds=2000 worst_microseconds=2000 over_one_millisecond=1"
                    " over_three_milliseconds=0") == 0); }

TEST(batch_times, ignores_a_phase_it_does_not_know)
{ BatchTimes times;
  times.took(BatchTimes::Phase::count, 5u);
  char bytes[64];
  av::StateWriter writer(bytes, sizeof bytes);
  times.report(writer);
  CHECK(std::strcmp(writer.dump(), "") == 0); }

TEST(batch_times, keeps_when_each_phase_over_three_milliseconds_ended_how_long_it_took_and_the_bytes_of_its_batch)
{ BatchTimes times;
  times.took(BatchTimes::Phase::running, 2000000u, 9000000u, 64u);
  times.took(BatchTimes::Phase::gpu, 5000000u, 20000000u, 0u);
  times.took(BatchTimes::Phase::running, 7000000u, 40000000u, 4096u);
  char bytes[1024];
  av::StateWriter writer(bytes, sizeof bytes);
  times.report(writer);
  CHECK(std::strstr(writer.dump(), "slow/0 phase=gpu ended_microseconds=20000 took_microseconds=5000 bytes=0\n"
                                   "slow/1 phase=running ended_microseconds=40000 took_microseconds=7000 bytes=4096") != nullptr); }
