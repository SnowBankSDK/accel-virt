#include "executor/opengl/gl_buffer_bindings.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <cstdint>

using av::GlBufferBindings;

namespace {

GLenum asked = 0u;
GLint  answer = 0;
std::uint32_t asked_count = 0u;

void integer(GLenum pname, GLint *value)
{
    asked = pname;
    asked_count++;
    *value = answer;
}

struct Rig {
    av::glproto::RealGl gl;
    GlBufferBindings    bindings{gl};

    Rig()
    {
        asked = 0u;
        answer = 0;
        asked_count = 0u;
        gl.glGetIntegerv = integer;
    }
};

struct Row {
    std::uint32_t target;
    std::uint32_t binding;
};

// The BufferTargetARB group of gl.xml and the GL_*_BUFFER_BINDING enum each one is read back through.
constexpr Row buffer_targets[] = {
    {0x8892u, 0x8894u}, {0x8893u, 0x8895u}, {0x88EBu, 0x88EDu}, {0x88ECu, 0x88EFu}, {0x8A11u, 0x8A28u},
    {0x8C2Au, 0x8C2Au}, {0x8C8Eu, 0x8C8Fu}, {0x8F36u, 0x8F36u}, {0x8F37u, 0x8F37u}, {0x8F3Fu, 0x8F43u},
    {0x90D2u, 0x90D3u}, {0x90EEu, 0x90EFu}, {0x9192u, 0x9193u}, {0x92C0u, 0x92C1u}, {0x80EEu, 0x80EFu},
};

}

TEST(gl_buffer_bindings, every_buffer_target_is_read_back_through_its_own_binding)
{ Rig rig;
  for (const Row &row : buffer_targets) {
      answer = static_cast<GLint>(row.target & 0xFFu);
      std::uint32_t buffer = 0u;
      CHECK(rig.bindings.bound(row.target, buffer));
      CHECK_EQ(asked, row.binding);
      CHECK_EQ(buffer, row.target & 0xFFu);
  }
  CHECK_EQ(asked_count, 15u); }

TEST(gl_buffer_bindings, the_texture_buffer_is_not_read_through_a_limit_or_a_texture_level_query)
{ Rig rig;
  answer = 4;
  std::uint32_t buffer = 0u;
  CHECK(rig.bindings.bound(0x8C2Au, buffer));
  CHECK(asked != 0x8C2Bu);
  CHECK(asked != 0x8C2Du);
  CHECK_EQ(buffer, 4u);
  CHECK(rig.bindings.bound(0x80EEu, buffer));
  CHECK_EQ(asked, 0x80EFu); }

TEST(gl_buffer_bindings, a_target_that_is_not_a_buffer_target_is_not_one_and_asks_the_driver_nothing)
{ Rig rig;
  answer = 9;
  const std::uint32_t strangers[] = {0u, 0x1234u, 0x9160u, 0x8C2Bu, 0x8C2Du, 0x80EFu, 0x0DE1u, 0xFFFFFFFFu};
  for (const std::uint32_t target : strangers) {
      std::uint32_t buffer = 7u;
      CHECK(!rig.bindings.bound(target, buffer));
      CHECK_EQ(buffer, 0u);
  }
  CHECK_EQ(asked_count, 0u); }

TEST(gl_buffer_bindings, nothing_bound_a_negative_name_or_no_query_is_no_buffer)
{ Rig rig;
  std::uint32_t buffer = 7u;
  CHECK(rig.bindings.bound(0x8892u, buffer));
  CHECK_EQ(buffer, 0u);
  answer = -3;
  buffer = 7u;
  CHECK(rig.bindings.bound(0x8892u, buffer));
  CHECK_EQ(buffer, 0u);
  rig.gl.glGetIntegerv = nullptr;
  answer = 5;
  buffer = 7u;
  CHECK(rig.bindings.bound(0x8892u, buffer));
  CHECK_EQ(buffer, 0u);
  CHECK(!rig.bindings.bound(0x9160u, buffer)); }
