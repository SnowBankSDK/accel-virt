#include "executor/opengl/gl_buffer_bindings.hpp"
#include "executor/opengl/gl_store_book.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <cstdint>

using av::GlBufferBindings;

namespace {

constexpr GLenum array_buffer = 0x8892u, element_array_buffer = 0x8893u, uniform_buffer = 0x8A11u;
constexpr GLenum transform_feedback_buffer = 0x8C8Eu, pixel_pack_buffer = 0x88EBu;
constexpr GLenum array_binding = 0x8894u, element_binding = 0x8895u, uniform_binding = 0x8A28u;
constexpr GLenum transform_feedback_binding = 0x8C8Fu, vertex_array_binding = 0x85B5u;

GLenum        asked = 0u;
std::uint32_t asked_count = 0u;
GLint         answers[4] = {};
GLenum        answered[4] = {};

void answer(GLenum pname, GLint value)
{
    for (std::uint32_t at = 0u; at < 4u; at++)
        if (answered[at] == pname || answered[at] == 0u) {
            answered[at] = pname;
            answers[at] = value;
            return;
        }
}

void integer(GLenum pname, GLint *value)
{
    asked = pname;
    asked_count++;
    *value = 0;
    for (std::uint32_t at = 0u; at < 4u; at++)
        if (answered[at] == pname) *value = answers[at];
}

struct Rig {
    av::FailingBlocks   blocks;
    av::GlStoreBook     book{blocks};
    av::glproto::RealGl gl;
    GlBufferBindings    bindings{blocks, gl, book};

    Rig()
    {
        asked = 0u;
        asked_count = 0u;
        for (std::uint32_t at = 0u; at < 4u; at++) answered[at] = 0u;
        gl.glGetIntegerv = integer;
        bindings.install();
    }

    void stored(std::uint32_t buffer)
    {
        constexpr av::GlBufferStores::Store store = {av::GlBufferStores::Kind::data, av::GlBufferStores::data_flags, 16u};
        CHECK_EQ(book.open(buffer, store), av::Status::ok);
        book.settle(0u);
    }

    std::uint32_t bound(GLenum target)
    {
        std::uint32_t buffer = 0xDEADu;
        CHECK(bindings.bound(target, buffer));
        return buffer;
    }
};

struct Row {
    std::uint32_t target;
    std::uint32_t binding;
};

// The BufferTargetARB group of gl.xml and the GL_*_BUFFER_BINDING enum each one is read back through.
constexpr Row buffer_targets[] = {
    {0x8892u, 0x8894u}, {0x88EBu, 0x88EDu}, {0x88ECu, 0x88EFu}, {0x8A11u, 0x8A28u}, {0x8C2Au, 0x8C2Au},
    {0x8C8Eu, 0x8C8Fu}, {0x8F36u, 0x8F36u}, {0x8F37u, 0x8F37u}, {0x8F3Fu, 0x8F43u}, {0x90D2u, 0x90D3u},
    {0x90EEu, 0x90EFu}, {0x9192u, 0x9193u}, {0x92C0u, 0x92C1u}, {0x80EEu, 0x80EFu},
};

}

TEST(gl_buffer_bindings, every_buffer_target_is_asked_once_through_its_own_binding_and_then_kept)
{ Rig rig;
  for (const Row &row : buffer_targets) {
      answer(row.binding, static_cast<GLint>(row.target & 0xFFu));
      const std::uint32_t before = asked_count;
      CHECK_EQ(rig.bound(row.target), row.target & 0xFFu);
      CHECK_EQ(asked, row.binding);
      CHECK_EQ(asked_count, before + 1u);
      for (std::uint32_t at = 0u; at < 4u; at++) answered[at] = 0u;
      CHECK_EQ(rig.bound(row.target), row.target & 0xFFu);
      CHECK_EQ(asked_count, before + 1u);
  }
  CHECK(rig.bindings.invariants_hold()); }

TEST(gl_buffer_bindings, the_texture_buffer_is_not_read_through_a_limit_or_a_texture_level_query)
{ Rig rig;
  answer(0x8C2Au, 4);
  CHECK_EQ(rig.bound(0x8C2Au), 4u);
  CHECK(asked != 0x8C2Bu);
  CHECK(asked != 0x8C2Du);
  rig.bound(0x80EEu);
  CHECK_EQ(asked, 0x80EFu); }

TEST(gl_buffer_bindings, a_target_that_is_not_a_buffer_target_is_not_one_and_asks_the_driver_nothing)
{ Rig rig;
  const std::uint32_t strangers[] = {0u, 0x1234u, 0x9160u, 0x8C2Bu, 0x8C2Du, 0x80EFu, 0x0DE1u, 0xFFFFFFFFu};
  for (const std::uint32_t target : strangers) {
      rig.bindings.bind(target, 5u);
      rig.bindings.unlearn(target);
      std::uint32_t buffer = 7u;
      CHECK(!rig.bindings.bound(target, buffer));
      CHECK_EQ(buffer, 0u);
  }
  CHECK_EQ(asked_count, 0u); }

TEST(gl_buffer_bindings, nothing_bound_a_negative_name_or_no_query_is_no_buffer)
{ Rig nothing;
  CHECK_EQ(nothing.bound(array_buffer), 0u);
  Rig negative;
  answer(array_binding, -3);
  CHECK_EQ(negative.bound(array_buffer), 0u);
  Rig no_query;
  no_query.gl.glGetIntegerv = nullptr;
  answer(array_binding, 5);
  CHECK_EQ(no_query.bound(array_buffer), 0u); }

TEST(gl_buffer_bindings, a_bind_of_zero_or_of_a_buffer_the_share_group_holds_a_store_for_is_kept_and_asks_nothing)
{ Rig rig;
  rig.stored(12u);
  CHECK(rig.gl.av_binding_user == &rig.bindings);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, array_buffer, 12u));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, pixel_pack_buffer, 12u));
  CHECK_EQ(rig.bound(array_buffer), 12u);
  CHECK_EQ(rig.bound(pixel_pack_buffer), 12u);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, array_buffer, 0u));
  CHECK_EQ(rig.bound(array_buffer), 0u);
  CHECK_EQ(asked_count, 0u); }

TEST(gl_buffer_bindings, a_bind_the_gl_may_refuse_has_the_binding_asked_once_after_it)
{ Rig rig;
  rig.stored(12u);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, array_buffer, 12u));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, array_buffer, 40u));
  answer(array_binding, 12);
  CHECK_EQ(rig.bound(array_buffer), 12u);
  CHECK_EQ(rig.bound(array_buffer), 12u);
  CHECK_EQ(asked_count, 1u);
  CHECK(rig.gl.av_hook_glBindBufferBase(rig.gl.av_binding_user, uniform_buffer, 3u, 12u));
  answer(uniform_binding, 5);
  CHECK_EQ(rig.bound(uniform_buffer), 5u);
  CHECK_EQ(asked, uniform_binding);
  CHECK(rig.gl.av_hook_glBindBufferRange(rig.gl.av_binding_user, transform_feedback_buffer, 1u, 12u, 0, 64));
  CHECK_EQ(rig.bound(transform_feedback_buffer), 0u);
  CHECK_EQ(asked_count, 3u);
  const std::uint32_t deleted[] = {12u};
  rig.book.forget(1, deleted);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, array_buffer, 12u));
  answer(array_binding, 0);
  CHECK_EQ(rig.bound(array_buffer), 0u);
  CHECK_EQ(asked_count, 4u); }

TEST(gl_buffer_bindings, the_element_binding_is_the_bound_vertex_array_s_and_each_vertex_array_keeps_its_own)
{ Rig rig;
  rig.stored(7u);
  rig.stored(11u);
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 3u));
  answer(vertex_array_binding, 3);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 7u));
  CHECK_EQ(asked, vertex_array_binding);
  CHECK_EQ(rig.bound(element_array_buffer), 7u);
  CHECK_EQ(asked_count, 1u);
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 4u));
  answer(vertex_array_binding, 4);
  answer(element_binding, 9);
  CHECK_EQ(rig.bound(element_array_buffer), 9u);
  CHECK_EQ(asked, element_binding);
  CHECK_EQ(asked_count, 3u);
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 3u));
  CHECK_EQ(rig.bound(element_array_buffer), 7u);
  CHECK(rig.gl.av_hook_glVertexArrayElementBuffer(rig.gl.av_binding_user, 4u, 11u));
  CHECK(rig.gl.av_hook_glVertexArrayElementBuffer(rig.gl.av_binding_user, 5u, 11u));
  CHECK_EQ(rig.bound(element_array_buffer), 7u);
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 4u));
  CHECK_EQ(rig.bound(element_array_buffer), 11u);
  CHECK_EQ(asked_count, 3u);
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 5u));
  answer(vertex_array_binding, 5);
  answer(element_binding, 15);
  CHECK_EQ(rig.bound(element_array_buffer), 15u);
  CHECK_EQ(asked_count, 5u);
  CHECK(rig.bindings.invariants_hold()); }

TEST(gl_buffer_bindings, a_vertex_array_never_bound_here_is_asked_before_its_element_binding)
{ Rig rig;
  rig.stored(10u);
  answer(vertex_array_binding, 6);
  answer(element_binding, 8);
  CHECK_EQ(rig.bound(element_array_buffer), 8u);
  CHECK_EQ(asked_count, 2u);
  CHECK_EQ(rig.bound(element_array_buffer), 8u);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 10u));
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 2u));
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 6u));
  CHECK_EQ(rig.bound(element_array_buffer), 10u);
  CHECK_EQ(asked_count, 2u); }

TEST(gl_buffer_bindings, an_element_bind_the_gl_may_refuse_has_that_vertex_array_s_element_binding_asked)
{ Rig rig;
  rig.stored(7u);
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 0u));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 7u));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 30u));
  CHECK_EQ(asked_count, 0u);
  answer(element_binding, 7);
  CHECK_EQ(rig.bound(element_array_buffer), 7u);
  CHECK_EQ(asked_count, 1u);
  CHECK(rig.gl.av_hook_glVertexArrayElementBuffer(rig.gl.av_binding_user, 0u, 7u));
  CHECK_EQ(rig.bound(element_array_buffer), 7u);
  CHECK_EQ(asked_count, 2u); }

TEST(gl_buffer_bindings, a_deleted_buffer_leaves_the_context_s_bindings_and_stays_attached_to_vertex_arrays_not_bound)
{ Rig rig;
  rig.stored(20u);
  rig.stored(21u);
  answer(vertex_array_binding, 1);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 20u));
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 2u));
  answer(vertex_array_binding, 2);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 20u));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, array_buffer, 20u));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, uniform_buffer, 20u));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, pixel_pack_buffer, 21u));
  CHECK_EQ(asked_count, 2u);
  const std::uint32_t deleted[] = {0u, 20u, 30u};
  rig.bindings.forget_buffers(3, deleted);
  rig.bindings.forget_buffers(1, nullptr);
  CHECK_EQ(rig.bound(element_array_buffer), 0u);
  CHECK_EQ(rig.bound(array_buffer), 0u);
  CHECK_EQ(rig.bound(uniform_buffer), 0u);
  CHECK_EQ(rig.bound(pixel_pack_buffer), 21u);
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 1u));
  CHECK_EQ(rig.bound(element_array_buffer), 20u);
  CHECK_EQ(asked_count, 2u); }

TEST(gl_buffer_bindings, deleting_the_bound_vertex_array_binds_zero_and_a_deleted_one_s_element_binding_is_asked_again)
{ Rig rig;
  rig.stored(4u);
  rig.stored(5u);
  rig.stored(6u);
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 0u));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 5u));
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 3u));
  answer(vertex_array_binding, 3);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 6u));
  CHECK_EQ(asked_count, 1u);
  const std::uint32_t arrays[] = {0u, 3u};
  CHECK(rig.gl.av_hook_glDeleteVertexArrays(rig.gl.av_binding_user, 2, arrays));
  CHECK(rig.gl.av_hook_glDeleteVertexArrays(rig.gl.av_binding_user, 1, nullptr));
  CHECK_EQ(rig.bound(element_array_buffer), 5u);
  CHECK_EQ(asked_count, 1u);
  CHECK(rig.gl.av_hook_glBindVertexArray(rig.gl.av_binding_user, 3u));
  answer(element_binding, 0);
  CHECK_EQ(rig.bound(element_array_buffer), 0u);
  CHECK_EQ(asked_count, 3u);
  const std::uint32_t other[] = {8u};
  CHECK(rig.gl.av_hook_glDeleteVertexArrays(rig.gl.av_binding_user, 1, other));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 4u));
  CHECK_EQ(rig.bound(element_array_buffer), 4u);
  CHECK_EQ(asked_count, 3u); }

TEST(gl_buffer_bindings, an_element_buffer_attached_by_name_belongs_to_that_vertex_array_until_it_is_deleted)
{ Rig rig;
  rig.stored(4u);
  rig.stored(9u);
  answer(vertex_array_binding, 3);
  rig.bindings.bind(element_array_buffer, 9u);
  rig.bindings.bind_vertex_array(2u);
  answer(vertex_array_binding, 2);
  rig.bindings.bind(element_array_buffer, 4u);
  CHECK_EQ(asked_count, 2u);
  rig.bindings.attach_elements(3u, 4u);
  rig.bindings.bind_vertex_array(3u);
  CHECK_EQ(rig.bound(element_array_buffer), 4u);
  rig.bindings.attach_elements(3u, 50u);
  rig.bindings.attach_elements(0u, 4u);
  answer(element_binding, 4);
  CHECK_EQ(rig.bound(element_array_buffer), 4u);
  CHECK_EQ(asked_count, 3u);
  rig.bindings.bind_vertex_array(2u);
  CHECK_EQ(rig.bound(element_array_buffer), 4u);
  CHECK_EQ(asked_count, 3u);
  const std::uint32_t gone[] = {2u, 3u};
  rig.bindings.forget_vertex_arrays(2, gone);
  answer(element_binding, 0);
  CHECK_EQ(rig.bound(element_array_buffer), 0u);
  CHECK_EQ(asked_count, 4u);
  rig.bindings.bind_vertex_array(2u);
  answer(vertex_array_binding, 2);
  answer(element_binding, 6);
  CHECK_EQ(rig.bound(element_array_buffer), 6u);
  CHECK_EQ(asked_count, 6u);
  CHECK(rig.bindings.invariants_hold()); }

TEST(gl_buffer_bindings, a_change_of_transform_feedback_object_has_only_the_transform_feedback_binding_asked_again)
{ Rig rig;
  rig.stored(3u);
  rig.stored(4u);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, transform_feedback_buffer, 3u));
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, array_buffer, 4u));
  CHECK(rig.gl.av_hook_glBindTransformFeedback(rig.gl.av_binding_user, 0x8E22u, 2u));
  answer(transform_feedback_binding, 9);
  CHECK_EQ(rig.bound(transform_feedback_buffer), 9u);
  CHECK_EQ(rig.bound(array_buffer), 4u);
  CHECK_EQ(asked_count, 1u);
  const std::uint32_t objects[] = {2u};
  CHECK(rig.gl.av_hook_glDeleteTransformFeedbacks(rig.gl.av_binding_user, 1, objects));
  answer(transform_feedback_binding, 0);
  CHECK_EQ(rig.bound(transform_feedback_buffer), 0u);
  CHECK_EQ(asked_count, 2u); }

TEST(gl_buffer_bindings, the_client_attribute_stack_and_a_restart_have_every_binding_asked_again)
{ Rig rig;
  rig.stored(3u);
  rig.stored(4u);
  for (std::uint32_t round = 0u; round < 4u; round++) {
      answer(vertex_array_binding, 2);
      CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 3u));
      CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, array_buffer, 4u));
      if (round == 0u) CHECK(rig.gl.av_hook_glPopClientAttrib(rig.gl.av_binding_user));
      if (round == 1u) CHECK(rig.gl.av_hook_glClientAttribDefaultEXT(rig.gl.av_binding_user, 0x2u));
      if (round == 2u) CHECK(rig.gl.av_hook_glPushClientAttribDefaultEXT(rig.gl.av_binding_user, 0x1u));
      if (round == 3u) rig.bindings.restart();
      asked_count = 0u;
      answer(element_binding, 0);
      answer(array_binding, 0);
      CHECK_EQ(rig.bound(element_array_buffer), 0u);
      CHECK_EQ(rig.bound(array_buffer), 0u);
      CHECK_EQ(asked_count, 3u);
  } }

TEST(gl_buffer_bindings, an_element_binding_there_is_no_room_to_keep_is_asked_each_time)
{ Rig rig;
  rig.stored(3u);
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  answer(vertex_array_binding, 2);
  CHECK(rig.gl.av_hook_glBindBuffer(rig.gl.av_binding_user, element_array_buffer, 3u));
  answer(element_binding, 5);
  CHECK_EQ(rig.bound(element_array_buffer), 5u);
  CHECK_EQ(rig.bound(element_array_buffer), 5u);
  CHECK_EQ(asked_count, 3u);
  rig.blocks.heal();
  CHECK_EQ(rig.bound(element_array_buffer), 5u);
  CHECK_EQ(rig.bound(element_array_buffer), 5u);
  CHECK_EQ(asked_count, 4u);
  CHECK(rig.bindings.invariants_hold()); }
