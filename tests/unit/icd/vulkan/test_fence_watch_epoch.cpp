#include "harness/framework/test_registry.hpp"
#include "icd/vulkan/fence_watch_epoch.hpp"

#include <cstdint>

using av::icd::FenceWatchEpoch;

TEST(fence_watch_epoch, a_cancel_with_no_wait_on_it_moves_nothing)
{ FenceWatchEpoch epoch;
  CHECK_EQ(epoch.current(), 0u);
  CHECK(!epoch.cancel());
  CHECK_EQ(epoch.current(), 0u);
  CHECK(epoch.invariants_hold()); }

TEST(fence_watch_epoch, every_cancel_while_a_wait_is_on_it_moves_the_epoch_until_the_last_wait_leaves)
{ FenceWatchEpoch epoch;
  epoch.enter();
  epoch.enter();
  CHECK(epoch.cancel());
  CHECK(epoch.cancel());
  CHECK_EQ(epoch.current(), 2u);
  epoch.leave();
  CHECK(epoch.cancel());
  CHECK_EQ(epoch.current(), 3u);
  epoch.leave();
  CHECK(!epoch.cancel());
  CHECK_EQ(epoch.current(), 3u);
  CHECK(epoch.invariants_hold()); }

TEST(fence_watch_epoch, its_invariants_refuse_more_leaves_than_entries)
{ FenceWatchEpoch epoch;
  epoch.leave();
  CHECK(!epoch.invariants_hold());
  epoch.enter();
  CHECK(epoch.invariants_hold()); }
