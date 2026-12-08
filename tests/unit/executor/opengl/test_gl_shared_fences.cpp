#include "executor/opengl/gl_shared_fences.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::GlSharedFences;

namespace {

int firsts = 0;
int seconds = 0;

}

TEST(gl_shared_fences, a_published_token_is_lent_until_its_fence_is_withdrawn)
{ GlSharedFences fences;
  CHECK(fences.borrow(5u, 0u) == nullptr);
  fences.publish(5u, &firsts);
  fences.publish(6u, &seconds);
  CHECK(fences.borrow(5u, 0u) == &firsts);
  CHECK(!fences.give_back(&firsts));
  CHECK(fences.borrow(6u, 0u) == &seconds);
  CHECK(!fences.give_back(&seconds));
  CHECK_EQ(fences.count(), 2u);
  CHECK(fences.withdraw(&firsts));
  CHECK(fences.borrow(5u, 0u) == nullptr);
  CHECK(fences.borrow(6u, 0u) == &seconds);
  CHECK(!fences.give_back(&seconds));
  CHECK(fences.withdraw(nullptr));
  CHECK(fences.withdraw(&firsts));
  CHECK_EQ(fences.count(), 1u);
  CHECK(fences.invariants_hold()); }

TEST(gl_shared_fences, a_fence_withdrawn_while_borrowed_is_deleted_by_its_last_borrower_and_never_by_its_owner)
{ GlSharedFences fences;
  fences.publish(5u, &firsts);
  CHECK(fences.borrow(5u, 0u) == &firsts);
  CHECK(fences.borrow(5u, 0u) == &firsts);
  CHECK(!fences.withdraw(&firsts));
  CHECK(fences.borrow(5u, 0u) == nullptr);
  CHECK_EQ(fences.count(), 1u);
  CHECK(fences.invariants_hold());
  CHECK(!fences.give_back(&firsts));
  CHECK(fences.invariants_hold());
  CHECK(fences.give_back(&firsts));
  CHECK(!fences.give_back(&firsts));
  CHECK_EQ(fences.count(), 0u);
  CHECK(fences.invariants_hold()); }

TEST(gl_shared_fences, a_fence_given_back_before_it_is_withdrawn_is_its_owners_to_delete)
{ GlSharedFences fences;
  fences.publish(5u, &firsts);
  CHECK(fences.borrow(5u, 0u) == &firsts);
  CHECK(!fences.give_back(&firsts));
  CHECK(fences.withdraw(&firsts));
  CHECK(!fences.give_back(&firsts));
  CHECK(!fences.give_back(nullptr));
  CHECK_EQ(fences.count(), 0u);
  CHECK(fences.invariants_hold()); }

TEST(gl_shared_fences, nothing_is_published_without_a_token_and_a_fence)
{ GlSharedFences fences;
  fences.publish(0u, &firsts);
  fences.publish(3u, nullptr);
  CHECK_EQ(fences.count(), 0u);
  CHECK(fences.borrow(0u, 0u) == nullptr);
  CHECK(fences.invariants_hold()); }

TEST(gl_shared_fences, the_oldest_row_is_overwritten_when_the_table_is_full)
{ GlSharedFences fences;
  static int fence[GlSharedFences::most_fences + 1u];
  for (std::uint32_t at = 0u; at <= GlSharedFences::most_fences; at++) fences.publish(at + 1u, &fence[at]);
  CHECK_EQ(fences.count(), GlSharedFences::most_fences);
  CHECK(fences.borrow(1u, 0u) == nullptr);
  CHECK(fences.borrow(GlSharedFences::most_fences + 1u, 0u) == &fence[GlSharedFences::most_fences]);
  CHECK(fences.invariants_hold()); }

TEST(gl_shared_fences, a_full_table_never_drops_a_borrowed_row_and_a_freed_row_is_taken_before_a_live_one)
{ GlSharedFences fences;
  static int fence[GlSharedFences::most_fences + 2u];
  for (std::uint32_t at = 0u; at < GlSharedFences::most_fences; at++) fences.publish(at + 1u, &fence[at]);
  CHECK(fences.borrow(1u, 0u) == &fence[0]);
  fences.publish(GlSharedFences::most_fences + 1u, &fence[GlSharedFences::most_fences]);
  CHECK(fences.borrow(2u, 0u) == nullptr);
  CHECK(!fences.withdraw(&fence[0]));
  CHECK(fences.give_back(&fence[0]));
  CHECK(fences.withdraw(&fence[9]));
  fences.publish(GlSharedFences::most_fences + 2u, &fence[GlSharedFences::most_fences + 1u]);
  CHECK(fences.borrow(3u, 0u) == &fence[2]);
  CHECK(!fences.give_back(&fence[2]));
  CHECK(fences.borrow(GlSharedFences::most_fences + 2u, 0u) == &fence[GlSharedFences::most_fences + 1u]);
  CHECK(!fences.give_back(&fence[GlSharedFences::most_fences + 1u]));
  CHECK_EQ(fences.count(), GlSharedFences::most_fences - 1u);
  CHECK(fences.invariants_hold()); }

TEST(gl_shared_fences, a_token_not_yet_published_is_awaited_until_the_time_is_up)
{ GlSharedFences fences;
  fences.publish(9u, &firsts);
  CHECK(fences.borrow(9u, 1000000u) == &firsts);
  CHECK(fences.borrow(5u, 1000000u) == nullptr);
  CHECK(fences.borrow(12u, 0u) == nullptr);
  CHECK(!fences.give_back(&firsts));
  CHECK(fences.invariants_hold()); }
