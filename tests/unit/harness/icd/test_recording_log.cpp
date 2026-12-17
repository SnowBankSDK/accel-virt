#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <atomic>
#include <cstdint>
#include <thread>

using av::RecordingLog;

TEST(recording_log, lines_written_at_once_by_two_threads_are_all_kept)
{ for (std::uint32_t round = 0u; round < 500u; round++) {
      RecordingLog               log;
      std::atomic<std::uint32_t> ready(0u);
      const auto write = [&log, &ready](const char *line) {
          ready.fetch_add(1u);
          while (ready.load() != 2u) {}
          for (std::uint32_t at = 0u; at < RecordingLog::max_lines / 2u; at++) log.write(line);
      };
      std::thread other(write, "the device was lost");
      write("a readback ended");
      other.join();
      CHECK_EQ(log.lines(), RecordingLog::max_lines);
      CHECK_EQ(log.holding("the device was lost"), RecordingLog::max_lines / 2u);
      CHECK_EQ(log.holding("a readback ended"), RecordingLog::max_lines / 2u);
  } }

TEST(recording_log, a_line_past_the_last_is_counted_and_not_kept)
{ RecordingLog log;
  for (std::uint32_t at = 0u; at < RecordingLog::max_lines; at++) log.write("kept");
  log.write("past the last");
  CHECK_EQ(log.lines(), RecordingLog::max_lines + 1u);
  CHECK_EQ(log.holding("kept"), RecordingLog::max_lines);
  CHECK_EQ(log.holding("past the last"), 0u); }
