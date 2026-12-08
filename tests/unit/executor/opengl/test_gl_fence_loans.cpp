#include "executor/opengl/gl_fence_loans.hpp"
#include "executor/opengl/gl_shared_fences.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <cstdint>

using av::GlFenceLoans;
using av::GlSharedFences;

namespace {

int first = 0;
int second = 0;
std::uint32_t deleted = 0u;
GLsync        last_deleted = nullptr;

void delete_sync(GLsync sync)
{ deleted++;
  last_deleted = sync; }

struct Rig {
    av::glproto::RealGl gl;
    GlSharedFences      shared;
    GlFenceLoans        loans{gl};

    Rig()
    { deleted = 0u;
      last_deleted = nullptr;
      gl.glDeleteSync = delete_sync;
      loans.join(&shared); }
};

}

TEST(gl_fence_loans, a_sibling_sync_is_borrowed_for_one_command_and_given_back_after_it)
{ Rig rig;
  rig.shared.publish(5u, &first);
  CHECK(rig.loans.borrow(5u, 0u) == &first);
  CHECK_EQ(rig.loans.count(), 1u);
  CHECK(rig.loans.invariants_hold());
  CHECK(!rig.shared.withdraw(&first));
  rig.loans.settle();
  CHECK_EQ(rig.loans.count(), 0u);
  CHECK_EQ(deleted, 1u);
  CHECK(last_deleted == static_cast<GLsync>(static_cast<void *>(&first)));
  CHECK_EQ(rig.shared.count(), 0u);
  CHECK(rig.loans.invariants_hold());
  CHECK(rig.shared.invariants_hold()); }

TEST(gl_fence_loans, a_sync_its_owner_still_holds_is_given_back_and_never_deleted_by_the_borrower)
{ Rig rig;
  rig.shared.publish(5u, &first);
  CHECK(rig.loans.borrow(5u, 0u) == &first);
  rig.loans.settle();
  CHECK_EQ(deleted, 0u);
  CHECK(rig.shared.withdraw(&first));
  CHECK_EQ(rig.shared.count(), 0u); }

TEST(gl_fence_loans, an_unknown_token_a_context_with_no_group_or_a_full_set_of_loans_lends_nothing)
{ Rig rig;
  CHECK(rig.loans.borrow(9u, 0u) == nullptr);
  CHECK_EQ(rig.loans.count(), 0u);
  rig.shared.publish(5u, &first);
  for (std::uint32_t at = 0u; at < GlFenceLoans::most_loans; at++) CHECK(rig.loans.borrow(5u, 0u) == &first);
  CHECK(rig.loans.borrow(5u, 0u) == nullptr);
  CHECK(rig.loans.invariants_hold());
  CHECK(!rig.shared.withdraw(&first));
  rig.loans.settle();
  CHECK_EQ(deleted, 1u);
  GlFenceLoans alone(rig.gl);
  rig.shared.publish(6u, &second);
  CHECK(alone.borrow(6u, 0u) == nullptr);
  alone.settle();
  CHECK(alone.invariants_hold()); }

TEST(gl_fence_loans, joining_another_group_gives_back_every_loan_first)
{ Rig rig;
  GlSharedFences other;
  rig.shared.publish(5u, &first);
  CHECK(rig.loans.borrow(5u, 0u) == &first);
  CHECK(!rig.shared.withdraw(&first));
  rig.loans.join(&other);
  CHECK_EQ(deleted, 1u);
  CHECK_EQ(rig.loans.count(), 0u);
  CHECK(rig.loans.invariants_hold());
  rig.gl.glDeleteSync = nullptr;
  other.publish(7u, &second);
  CHECK(rig.loans.borrow(7u, 0u) == &second);
  CHECK(!other.withdraw(&second));
  rig.loans.settle();
  CHECK_EQ(deleted, 1u);
  CHECK_EQ(other.count(), 0u); }
