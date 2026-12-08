#include "executor/opengl/gl_private_buffers.hpp"
#include "executor/opengl/gl_reserved_buffers.hpp"
#include "executor/shim/gl_shared_buffer.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <cstdint>

using av::GlPrivateBuffers;
using av::GlReservedBuffers;

namespace {

struct Driver {
    GLuint        next = 0u;
    std::uint32_t created = 0u, generated = 0u, delete_calls = 0u, deleted_count = 0u;
    GLuint        deleted[512] = {};
    bool          deleted_name(GLuint name) const
    {
        for (std::uint32_t at = 0u; at < deleted_count; at++)
            if (deleted[at] == name) return true;
        return false;
    }
};

Driver driver;

void create_buffers(GLsizei count, GLuint *names)
{
    driver.created++;
    for (GLsizei at = 0; at < count; at++) names[at] = driver.next != 0u ? driver.next++ : 0u;
}

void generate_buffers(GLsizei count, GLuint *names)
{
    driver.generated++;
    for (GLsizei at = 0; at < count; at++) names[at] = driver.next++;
}

void delete_buffers(GLsizei count, const GLuint *names)
{
    driver.delete_calls++;
    for (GLsizei at = 0; at < count && driver.deleted_count < 512u; at++) driver.deleted[driver.deleted_count++] = names[at];
}

av::glproto::RealGl table()
{ driver = Driver{};
  driver.next = 40u;
  av::glproto::RealGl gl;
  gl.glCreateBuffers = create_buffers;
  gl.glGenBuffers = generate_buffers;
  gl.glDeleteBuffers = delete_buffers;
  return gl; }

}

TEST(gl_private_buffers, a_guest_delete_sweeping_every_name_frees_the_guest_s_buffers_and_never_the_executor_s)
{ const av::glproto::RealGl gl = table();
  GlPrivateBuffers privates(gl);
  GLuint scratch = 0u;
  CHECK(privates.make(scratch));
  CHECK_EQ(scratch, 40u);
  CHECK_EQ(driver.created, 1u);
  CHECK(privates.holds(40u));
  CHECK(privates.invariants_hold());
  GLuint sweep[100];
  for (GLuint at = 0u; at < 100u; at++) sweep[at] = at;
  privates.spare(100, sweep);
  CHECK(!driver.deleted_name(40u));
  CHECK(!driver.deleted_name(0u));
  CHECK(driver.deleted_name(1u));
  CHECK(driver.deleted_name(39u));
  CHECK(driver.deleted_name(41u));
  CHECK(driver.deleted_name(99u));
  CHECK_EQ(driver.deleted_count, 98u);
  CHECK_EQ(driver.delete_calls, 2u);
  CHECK(privates.holds(40u));
  CHECK(privates.invariants_hold()); }

TEST(gl_private_buffers, a_name_destroyed_by_the_executor_is_deleted_once_and_is_the_guest_s_to_delete_after)
{ const av::glproto::RealGl gl = table();
  GlPrivateBuffers privates(gl);
  GLuint ring = 0u;
  CHECK(privates.make(ring));
  privates.destroy(ring);
  CHECK_EQ(driver.deleted_count, 1u);
  CHECK_EQ(driver.deleted[0], ring);
  CHECK(!privates.holds(ring));
  privates.destroy(ring);
  privates.destroy(0u);
  CHECK_EQ(driver.deleted_count, 1u);
  const GLuint again[] = {ring};
  privates.spare(1, again);
  CHECK_EQ(driver.deleted_count, 2u);
  CHECK(privates.invariants_hold()); }

TEST(gl_private_buffers, a_name_this_context_no_longer_holds_is_never_deleted_by_it)
{ const av::glproto::RealGl gl = table();
  GlPrivateBuffers privates(gl);
  GLuint made = 0u;
  CHECK(privates.make(made));
  privates.forget(made);
  CHECK(!privates.holds(made));
  privates.destroy(made);
  privates.destroy(77u);
  CHECK_EQ(driver.delete_calls, 0u);
  av::GlSharedBuffer shared;
  privates.destroy_over(shared, 3u, 77u);
  CHECK_EQ(driver.delete_calls, 0u);
  CHECK(privates.invariants_hold()); }

TEST(gl_private_buffers, contexts_of_one_share_group_keep_each_other_s_names_from_the_guest)
{ const av::glproto::RealGl gl = table();
  GlReservedBuffers group;
  GlPrivateBuffers  first(gl);
  GlPrivateBuffers  second(gl);
  first.join(group);
  second.join(group);
  GLuint pack = 0u, ring = 0u;
  CHECK(first.make(pack));
  CHECK(second.make(ring));
  CHECK_EQ(group.count(), 2u);
  const GLuint both[] = {pack, ring, 7u};
  second.spare(3, both);
  first.spare(3, both);
  CHECK(!driver.deleted_name(pack));
  CHECK(!driver.deleted_name(ring));
  CHECK_EQ(driver.deleted_count, 2u);
  second.destroy(pack);
  CHECK(!driver.deleted_name(pack));
  CHECK(first.holds(pack));
  first.part();
  CHECK_EQ(group.count(), 1u);
  CHECK(!first.holds(pack));
  CHECK(second.holds(ring));
  CHECK(first.invariants_hold());
  CHECK(second.invariants_hold());
  CHECK(group.invariants_hold());
  second.part();
  CHECK_EQ(group.count(), 0u); }

TEST(gl_private_buffers, joining_a_group_drops_what_the_context_held_alone)
{ const av::glproto::RealGl gl = table();
  GlReservedBuffers group;
  GlPrivateBuffers  privates(gl);
  GLuint alone = 0u;
  CHECK(privates.make(alone));
  privates.join(group);
  CHECK(!privates.holds(alone));
  CHECK_EQ(group.count(), 0u);
  CHECK(privates.invariants_hold()); }

TEST(gl_private_buffers, a_driver_with_only_gen_buffers_still_makes_a_held_name)
{ av::glproto::RealGl gl = table();
  gl.glCreateBuffers = nullptr;
  GlPrivateBuffers privates(gl);
  GLuint made = 0u;
  CHECK(privates.make(made));
  CHECK_EQ(driver.generated, 1u);
  CHECK(privates.holds(made)); }

TEST(gl_private_buffers, no_name_is_made_that_could_not_be_deleted_or_held)
{ av::glproto::RealGl gl = table();
  gl.glDeleteBuffers = nullptr;
  GlPrivateBuffers privates(gl);
  GLuint made = 5u;
  CHECK(!privates.make(made));
  CHECK_EQ(made, 0u);
  CHECK_EQ(driver.created, 0u);
  privates.spare(1, &made);
  av::glproto::RealGl bare;
  GlPrivateBuffers    nothing(bare);
  CHECK(!nothing.make(made));
  gl = table();
  driver.next = 0u;
  GlPrivateBuffers refused(gl);
  CHECK(!refused.make(made));
  CHECK_EQ(driver.delete_calls, 0u); }

TEST(gl_private_buffers, a_name_the_driver_hands_out_while_it_is_still_held_is_deleted_and_refused)
{ const av::glproto::RealGl gl = table();
  GlReservedBuffers group;
  GlPrivateBuffers  first(gl);
  GlPrivateBuffers  second(gl);
  first.join(group);
  second.join(group);
  GLuint made = 0u;
  CHECK(first.make(made));
  driver.next = made;
  GLuint twice = 0u;
  CHECK(!second.make(twice));
  CHECK_EQ(twice, 0u);
  CHECK_EQ(driver.deleted_count, 1u);
  CHECK(first.holds(made));
  CHECK(group.invariants_hold()); }

TEST(gl_private_buffers, a_full_share_group_makes_no_more_names_and_gives_the_one_it_made_back)
{ const av::glproto::RealGl gl = table();
  GlReservedBuffers group;
  GlPrivateBuffers  privates(gl);
  privates.join(group);
  GLuint made = 0u;
  for (std::uint32_t at = 0u; at < GlReservedBuffers::capacity; at++) CHECK(privates.make(made));
  CHECK(!privates.make(made));
  CHECK_EQ(driver.deleted_count, 1u);
  CHECK_EQ(group.count(), GlReservedBuffers::capacity);
  privates.part();
  CHECK_EQ(group.count(), 0u); }

TEST(gl_private_buffers, a_shared_buffer_the_host_cannot_make_holds_nothing)
{ const av::glproto::RealGl gl = table();
  GlPrivateBuffers  privates(gl);
  av::GlSharedBuffer shared;
  std::uint32_t      memory = 9u, buffer = 9u;
  CHECK(!privates.make_over(shared, -1, 4096u, memory, buffer));
  CHECK_EQ(memory, 9u);
  CHECK_EQ(buffer, 9u);
  CHECK(privates.invariants_hold()); }
