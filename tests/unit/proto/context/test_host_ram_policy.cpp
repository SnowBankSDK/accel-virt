#include "harness/framework/test_registry.hpp"
#include "proto/context/host_ram_policy.hpp"

#include <cstdint>

using av::HostRamPolicy;

namespace {

constexpr std::uint64_t gib = 1ull << 30;

}

TEST(host_ram_policy, auto_keeps_a_quarter_of_the_host_and_never_less_than_four_gibibytes_for_the_desktop)
{ const HostRamPolicy policy;
  CHECK_EQ(policy.reserve_for(30 * gib), 7 * gib + gib / 2u);
  CHECK_EQ(policy.reserve_for(64 * gib), 16 * gib);
  CHECK_EQ(policy.reserve_for(8 * gib), 4 * gib);
  CHECK_EQ(policy.reserve_for(16 * gib), 4 * gib); }

TEST(host_ram_policy, the_budget_is_what_the_guest_ram_and_the_reserve_leave_of_the_host)
{ const HostRamPolicy policy;
  CHECK_EQ(policy.budget_for(30 * gib, 9 * gib), 13 * gib + gib / 2u);
  CHECK_EQ(policy.budget_for(64 * gib, 8 * gib), 40 * gib);
  CHECK_EQ(policy.budget_for(16 * gib, 4 * gib), 8 * gib); }

TEST(host_ram_policy, a_host_with_nothing_left_still_gets_the_least_budget_not_zero_which_would_mean_unlimited)
{ const HostRamPolicy policy;
  CHECK_EQ(policy.budget_for(8 * gib, 6 * gib), HostRamPolicy::least_budget);
  CHECK_EQ(policy.budget_for(8 * gib, 100 * gib), HostRamPolicy::least_budget);
  CHECK_EQ(policy.budget_for(2 * gib, 0u), HostRamPolicy::least_budget); }

TEST(host_ram_policy, a_host_whose_memory_is_unknown_has_the_least_budget_and_the_least_floor)
{ const HostRamPolicy policy;
  CHECK_EQ(policy.budget_for(0u, 4 * gib), HostRamPolicy::least_budget);
  CHECK_EQ(policy.budget_for(0u, 0u), HostRamPolicy::least_budget);
  CHECK_EQ(policy.floor_for(0u), HostRamPolicy::least_floor);
  CHECK_EQ(HostRamPolicy(4096u).budget_for(0u, 4 * gib), HostRamPolicy::least_budget);
  CHECK_EQ(HostRamPolicy(4096u).floor_for(0u), 4 * gib); }

TEST(host_ram_policy, an_explicit_reserve_replaces_the_auto_one_and_is_never_below_half_a_gibibyte)
{ CHECK_EQ(HostRamPolicy(2048u).reserve_for(30 * gib), 2 * gib);
  CHECK_EQ(HostRamPolicy(2048u).budget_for(30 * gib, 9 * gib), 19 * gib);
  CHECK_EQ(HostRamPolicy(1u).reserve_for(30 * gib), gib / 2u);
  CHECK_EQ(HostRamPolicy(16384u).budget_for(30 * gib, 9 * gib), 5 * gib);
  CHECK_EQ(HostRamPolicy(2048u).reserve_mib(), 2048u);
  CHECK_EQ(HostRamPolicy().reserve_mib(), 0u); }

TEST(host_ram_policy, the_auto_floor_is_a_sixteenth_of_the_host_and_never_less_than_two_gibibytes_whatever_the_guest_holds)
{ const HostRamPolicy policy;
  CHECK_EQ(policy.floor_for(30 * gib), 2 * gib);
  CHECK_EQ(policy.floor_for(32 * gib), 2 * gib);
  CHECK_EQ(policy.floor_for(40 * gib), 2 * gib + gib / 2u);
  CHECK_EQ(policy.floor_for(64 * gib), 4 * gib);
  CHECK_EQ(policy.floor_for(8 * gib), 2 * gib);
  CHECK_EQ(policy.floor_for(16 * gib), 2 * gib); }

TEST(host_ram_policy, the_auto_floor_of_a_busy_host_stays_below_what_a_fully_touched_guest_leaves_available)
{ const HostRamPolicy policy;
  CHECK(policy.floor_for(30 * gib + gib / 2u) < 6 * gib);
  CHECK(policy.floor_for(30 * gib + gib / 2u) < policy.reserve_for(30 * gib + gib / 2u) / 3u); }

TEST(host_ram_policy, an_explicit_floor_is_what_was_asked_and_never_below_half_a_gibibyte)
{ CHECK_EQ(HostRamPolicy(2048u).floor_for(30 * gib), 2 * gib);
  CHECK_EQ(HostRamPolicy(16384u).floor_for(30 * gib), 16 * gib);
  CHECK_EQ(HostRamPolicy(1u).floor_for(30 * gib), gib / 2u); }

TEST(host_ram_policy, a_host_that_uses_more_than_its_reserve_has_the_budget_of_what_it_has_available)
{ const HostRamPolicy policy;
  const std::uint64_t budget = policy.budget_for(16 * gib, 5 * gib);
  CHECK_EQ(budget, 7 * gib);
  CHECK_EQ(policy.budget_within(budget, 16 * gib, 11 * gib, 5 * gib), 4 * gib);
  CHECK_EQ(policy.budget_within(budget, 16 * gib, 9 * gib + gib / 2u, 0u), 7 * gib);
  CHECK_EQ(policy.budget_within(budget, 16 * gib, 16 * gib, 5 * gib), budget);
  CHECK_EQ(policy.budget_within(budget, 16 * gib, 3 * gib, 5 * gib), HostRamPolicy::least_budget);
  CHECK_EQ(policy.budget_within(budget, 16 * gib, 0u, 5 * gib), budget);
  CHECK_EQ(policy.budget_within(0u, 16 * gib, 9 * gib, 5 * gib), 0u); }

TEST(host_ram_policy, video_memory_that_is_the_hosts_ram_is_the_budget_less_the_staging_share)
{ const HostRamPolicy policy;
  CHECK_EQ(policy.video_share_of(4 * gib), 4 * gib - HostRamPolicy::staging_share);
  CHECK_EQ(policy.video_share_of(gib), gib / 2u);
  CHECK_EQ(policy.video_share_of(0u), 0u); }

TEST(host_ram_policy, a_vm_is_owed_the_guest_ram_it_has_not_touched_and_the_stacks_share_it_has_not_taken)
{ const HostRamPolicy policy;
  CHECK_EQ(policy.owed_to(5 * gib, 0u, 0u), 5 * gib + HostRamPolicy::stack_share);
  CHECK_EQ(policy.owed_to(5 * gib, gib, 2 * gib), 3 * gib + HostRamPolicy::stack_share - gib);
  CHECK_EQ(policy.owed_to(5 * gib, 3 * gib, 6 * gib), 0u); }

TEST(host_ram_policy, windows_is_told_the_share_of_what_the_host_has_and_no_less_than_an_application_can_use)
{ const HostRamPolicy policy;
  CHECK_EQ(policy.video_told(7 * gib, 4 * gib), 4 * gib - HostRamPolicy::staging_share);
  CHECK_EQ(policy.video_told(7 * gib, gib), HostRamPolicy::least_video);
  CHECK_EQ(policy.video_told(2 * gib, gib), 2 * gib - HostRamPolicy::staging_share);
  CHECK_EQ(policy.video_told(7 * gib, 7 * gib), 7 * gib - HostRamPolicy::staging_share); }
