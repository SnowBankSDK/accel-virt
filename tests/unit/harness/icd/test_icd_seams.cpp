#include "core/platform/shared_thread_lock.hpp"
#include "core/platform/thread_lock.hpp"
#include "core/support/status.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/lock_trace.hpp"
#include "harness/icd/recording_log.hpp"
#include "harness/icd/recording_thread_lock.hpp"
#include "core/log/log_sink.hpp"

#include <cstdint>
#include <cstring>

using av::LockTrace;
using av::RecordingLog;
using av::RecordingThreadLock;
using av::Status;

TEST(recording_thread_lock, traces_acquire_and_release_of_each_lock_in_order)
{ LockTrace trace;
  RecordingThreadLock outer(trace, 'S');
  RecordingThreadLock inner(trace, 'H');
  av::ThreadLock &seam = outer;
  seam.acquire();
  CHECK(outer.held());
  CHECK(!inner.held());
  inner.acquire();
  inner.release();
  seam.release();
  CHECK(!outer.held());
  CHECK(std::strcmp(trace.text(), "SHhs") == 0);
  CHECK_EQ(outer.acquisitions(), 1u);
  CHECK_EQ(inner.acquisitions(), 1u);
  CHECK(!outer.claim_violation()); }

TEST(recording_thread_lock, a_recursive_acquire_is_a_violation_and_does_not_count)
{ LockTrace trace;
  RecordingThreadLock lock(trace, 'S');
  lock.acquire();
  lock.acquire();
  CHECK_EQ(lock.acquisitions(), 1u);
  CHECK(lock.held());
  lock.release();
  CHECK(!lock.held());
  CHECK(lock.claim_violation());
  CHECK(!lock.claim_violation());
  CHECK(std::strcmp(trace.text(), "SSs") == 0); }

TEST(recording_thread_lock, a_release_of_a_lock_not_held_is_a_violation)
{ LockTrace trace;
  RecordingThreadLock lock(trace, 'H');
  lock.release();
  CHECK(!lock.held());
  CHECK(lock.claim_violation());
  CHECK(std::strcmp(trace.text(), "h") == 0); }

TEST(recording_thread_lock, an_unclaimed_violation_or_a_held_lock_fails_the_test)
{ LockTrace trace;
  { RecordingThreadLock lock(trace, 'S');
    lock.release(); }
  CHECK(av::TestRegistry::instance().take_current_failure());
  { RecordingThreadLock lock(trace, 'S');
    lock.acquire(); }
  CHECK(av::TestRegistry::instance().take_current_failure());
  { RecordingThreadLock lock(trace, 'S');
    lock.acquire();
    lock.release(); }
  CHECK(!av::TestRegistry::instance().take_current_failure()); }

TEST(recording_thread_lock, a_shared_hold_is_counted_apart_from_exclusive_ones_and_traced_like_them)
{ LockTrace trace;
  RecordingThreadLock lock(trace, 'H');
  av::SharedThreadLock &seam = lock;
  seam.acquire_shared();
  CHECK(lock.held_shared());
  CHECK(!lock.held());
  seam.release_shared();
  CHECK(!lock.held_shared());
  lock.acquire();
  lock.release();
  CHECK_EQ(lock.shared_acquisitions(), 1u);
  CHECK_EQ(lock.acquisitions(), 1u);
  CHECK(!lock.claim_violation());
  CHECK(std::strcmp(trace.text(), "HhHh") == 0); }

TEST(recording_thread_lock, taking_a_lock_again_in_either_mode_while_it_is_held_is_a_violation)
{ LockTrace trace;
  RecordingThreadLock lock(trace, 'H');
  lock.acquire_shared();
  lock.acquire_shared();
  lock.acquire();
  CHECK(!lock.try_acquire());
  CHECK_EQ(lock.shared_acquisitions(), 1u);
  CHECK_EQ(lock.acquisitions(), 0u);
  lock.release_shared();
  lock.acquire();
  lock.acquire_shared();
  lock.release();
  CHECK_EQ(lock.shared_acquisitions(), 1u);
  CHECK_EQ(lock.acquisitions(), 1u);
  CHECK(lock.claim_violation());
  CHECK(lock.claim_violation());
  CHECK(lock.claim_violation());
  CHECK(!lock.claim_violation());
  CHECK(std::strcmp(trace.text(), "HHH!hHHh") == 0); }

TEST(recording_thread_lock, a_shared_release_of_a_lock_not_held_shared_is_a_violation)
{ LockTrace trace;
  RecordingThreadLock lock(trace, 'H');
  lock.release_shared();
  lock.acquire();
  lock.release_shared();
  CHECK(lock.held());
  lock.release();
  CHECK(lock.claim_violation());
  CHECK(lock.claim_violation());
  CHECK(!lock.claim_violation()); }

TEST(recording_thread_lock, a_lock_still_held_shared_fails_the_test)
{ LockTrace trace;
  { RecordingThreadLock lock(trace, 'S');
    lock.acquire_shared(); }
  CHECK(av::TestRegistry::instance().take_current_failure()); }

TEST(lock_trace, is_cut_at_its_capacity_and_marks_the_cut)
{ LockTrace trace;
  for (std::uint32_t event = 0u; event < LockTrace::capacity + 3u; event++) trace.append('S');
  CHECK_EQ(std::strlen(trace.text()), LockTrace::capacity);
  CHECK_EQ(trace.text()[LockTrace::capacity - 1u], '~');
  CHECK_EQ(trace.text()[LockTrace::capacity - 2u], 'S');
  trace.clear();
  CHECK_EQ(std::strlen(trace.text()), 0u);
  trace.append('H');
  CHECK(std::strcmp(trace.text(), "H") == 0); }

TEST(recording_log, keeps_each_line_and_finds_what_they_hold)
{ RecordingLog log;
  av::LogSink &sink = log;
  CHECK_EQ(log.lines(), 0u);
  CHECK(std::strcmp(log.line(0u), "") == 0);
  sink.write("avvk: refused 4");
  sink.write("avvk: refused 3");
  CHECK_EQ(log.lines(), 2u);
  CHECK(std::strcmp(log.line(1u), "avvk: refused 3") == 0);
  CHECK_EQ(log.holding("refused"), 2u);
  CHECK_EQ(log.holding("refused 4"), 1u);
  CHECK_EQ(log.holding("accepted"), 0u); }

TEST(recording_log, counts_lines_past_its_bound_and_cuts_long_ones)
{ RecordingLog log;
  char long_line[RecordingLog::line_bytes * 2u] = {};
  std::memset(long_line, 'x', sizeof long_line - 1u);
  log.write(long_line);
  CHECK_EQ(std::strlen(log.line(0u)), RecordingLog::line_bytes - 1u);
  for (std::uint32_t line = 1u; line < RecordingLog::max_lines + 2u; line++) log.write("again");
  CHECK_EQ(log.lines(), RecordingLog::max_lines + 2u);
  CHECK_EQ(log.holding("again"), RecordingLog::max_lines - 1u);
  CHECK(std::strcmp(log.line(RecordingLog::max_lines), "") == 0); }
