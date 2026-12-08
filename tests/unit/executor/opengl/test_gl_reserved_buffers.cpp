#include "executor/opengl/gl_reserved_buffers.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::GlReservedBuffers;
using av::Status;

namespace {

int first_owner = 0;
int second_owner = 0;

}

TEST(gl_reserved_buffers, a_reserved_name_is_held_until_its_owner_releases_it)
{ GlReservedBuffers table;
  { GlReservedBuffers::Hold hold(table);
    CHECK(!hold.reserved(5u));
    CHECK_EQ(hold.reserve(&first_owner, 5u), Status::ok);
    CHECK(hold.reserved(5u));
    CHECK(!hold.reserved(6u)); }
  CHECK_EQ(table.count(), 1u);
  CHECK(table.invariants_hold());
  { GlReservedBuffers::Hold hold(table);
    CHECK(!hold.release(&second_owner, 5u));
    CHECK(hold.reserved(5u));
    CHECK(hold.release(&first_owner, 5u));
    CHECK(!hold.reserved(5u));
    CHECK(!hold.release(&first_owner, 5u)); }
  CHECK_EQ(table.count(), 0u);
  CHECK(table.invariants_hold()); }

TEST(gl_reserved_buffers, a_name_already_held_by_anyone_or_with_no_owner_or_the_zero_name_is_refused)
{ GlReservedBuffers table;
  GlReservedBuffers::Hold hold(table);
  CHECK_EQ(hold.reserve(&first_owner, 9u), Status::ok);
  CHECK_EQ(hold.reserve(&second_owner, 9u), Status::invalid_state);
  CHECK_EQ(hold.reserve(&first_owner, 9u), Status::invalid_state);
  CHECK_EQ(hold.reserve(nullptr, 10u), Status::invalid_parameter);
  CHECK_EQ(hold.reserve(&first_owner, 0u), Status::invalid_parameter);
  CHECK(!hold.reserved(0u));
  CHECK(!hold.release(&first_owner, 0u));
  CHECK(hold.reserved(9u));
  CHECK(!hold.reserved(10u)); }

TEST(gl_reserved_buffers, a_full_table_refuses_the_next_name_and_takes_one_again_after_a_release)
{ GlReservedBuffers table;
  { GlReservedBuffers::Hold hold(table);
    for (std::uint32_t name = 1u; name <= GlReservedBuffers::capacity; name++)
        CHECK_EQ(hold.reserve(&first_owner, name), Status::ok);
    CHECK_EQ(hold.reserve(&first_owner, GlReservedBuffers::capacity + 1u), Status::no_memory);
    CHECK(hold.release(&first_owner, 1u));
    CHECK_EQ(hold.reserve(&second_owner, GlReservedBuffers::capacity + 1u), Status::ok);
    CHECK(hold.reserved(GlReservedBuffers::capacity)); }
  CHECK_EQ(table.count(), GlReservedBuffers::capacity);
  CHECK(table.invariants_hold()); }

TEST(gl_reserved_buffers, releasing_everything_of_one_owner_leaves_every_other_owner_s_names)
{ GlReservedBuffers table;
  { GlReservedBuffers::Hold hold(table);
    CHECK_EQ(hold.reserve(&first_owner, 1u), Status::ok);
    CHECK_EQ(hold.reserve(&second_owner, 2u), Status::ok);
    CHECK_EQ(hold.reserve(&first_owner, 3u), Status::ok);
    CHECK_EQ(hold.reserve(&first_owner, 4u), Status::ok);
    CHECK_EQ(hold.reserve(&second_owner, 5u), Status::ok); }
  table.release_all(&first_owner);
  CHECK_EQ(table.count(), 2u);
  CHECK(table.invariants_hold());
  { GlReservedBuffers::Hold hold(table);
    CHECK(!hold.reserved(1u));
    CHECK(hold.reserved(2u));
    CHECK(!hold.reserved(3u));
    CHECK(!hold.reserved(4u));
    CHECK(hold.reserved(5u)); }
  table.release_all(&second_owner);
  table.release_all(&second_owner);
  CHECK_EQ(table.count(), 0u);
  CHECK(table.invariants_hold()); }
