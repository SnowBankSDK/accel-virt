#include "harness/framework/test_registry.hpp"
#include "harness/icd/lock_trace.hpp"
#include "harness/icd/recording_thread_lock.hpp"
#include "icd/common/shared_lock_hold.hpp"

#include <cstring>

namespace {

bool held_shared_inside(av::RecordingThreadLock &lock)
{
    const av::icd::SharedLockHold hold(lock);
    return lock.held_shared() && !lock.held();
}

}

TEST(shared_lock_hold, holds_the_lock_shared_for_its_scope_and_no_longer)
{ av::LockTrace           trace;
  av::RecordingThreadLock lock(trace, 'H');
  CHECK(held_shared_inside(lock));
  CHECK(!lock.held_shared());
  CHECK(held_shared_inside(lock));
  CHECK(!lock.held_shared());
  CHECK_EQ(lock.shared_acquisitions(), 2u);
  CHECK_EQ(lock.acquisitions(), 0u);
  CHECK(!lock.claim_violation());
  CHECK(std::strcmp(trace.text(), "HhHh") == 0); }
