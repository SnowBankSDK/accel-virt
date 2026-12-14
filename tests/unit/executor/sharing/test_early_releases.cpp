#include "executor/sharing/early_releases.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::EarlyReleases;

TEST(early_releases, an_id_noted_is_taken_once_and_only_under_its_own_domain)
{ EarlyReleases early;
  CHECK(!early.take(1u, 7u));
  early.note(1u, 7u);
  CHECK_EQ(early.waiting(), 1u);
  CHECK(!early.take(2u, 7u));
  CHECK(!early.take(1u, 8u));
  CHECK(early.take(1u, 7u));
  CHECK(!early.take(1u, 7u));
  CHECK_EQ(early.waiting(), 0u);
  CHECK_EQ(early.noted(), 1u);
  CHECK_EQ(early.taken(), 1u);
  CHECK_EQ(early.displaced(), 0u);
  CHECK(early.invariants_hold()); }

TEST(early_releases, id_0_is_never_noted_or_taken)
{ EarlyReleases early;
  early.note(1u, 0u);
  CHECK_EQ(early.waiting(), 0u);
  CHECK_EQ(early.noted(), 0u);
  CHECK(!early.take(1u, 0u));
  early.note(1u, 3u);
  CHECK(!early.take(1u, 0u));
  CHECK(early.invariants_hold()); }

TEST(early_releases, a_domain_forgotten_loses_its_ids_and_no_other_s)
{ EarlyReleases early;
  early.note(1u, 3u);
  early.note(2u, 3u);
  early.note(1u, 4u);
  early.forget_domain(1u);
  CHECK_EQ(early.waiting(), 1u);
  CHECK(!early.take(1u, 3u));
  CHECK(!early.take(1u, 4u));
  CHECK(early.take(2u, 3u));
  early.forget_domain(9u);
  CHECK(early.invariants_hold()); }

TEST(early_releases, a_full_table_gives_up_its_oldest_id_and_counts_it)
{ EarlyReleases early;
  for (std::uint64_t id = 1u; id <= EarlyReleases::capacity; id++) early.note(1u, id);
  CHECK_EQ(early.waiting(), EarlyReleases::capacity);
  CHECK_EQ(early.displaced(), 0u);
  early.note(1u, 5000u);
  CHECK_EQ(early.waiting(), EarlyReleases::capacity);
  CHECK_EQ(early.displaced(), 1u);
  CHECK(!early.take(1u, 1u));
  CHECK(early.take(1u, 2u));
  CHECK(early.take(1u, 5000u));
  early.note(1u, 5001u);
  CHECK_EQ(early.displaced(), 1u);
  CHECK(early.take(1u, 5001u));
  CHECK(early.take(1u, EarlyReleases::capacity));
  CHECK(early.invariants_hold()); }
