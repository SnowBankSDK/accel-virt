#include "executor/opengl/gl_error_queue.hpp"
#include "executor/opengl/gl_texture_targets.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"
#include "proto/submission/gl_error_word.hpp"

#include <cstdint>

using av::GlErrorQueue;
using av::GlErrorWord;
using av::GlTextureTargets;

namespace {

constexpr std::uint32_t texture_2d = 0x0DE1u, texture_cube_map = 0x8513u, texture_2d_array = 0x8C1Au;
constexpr std::uint32_t texture_binding_cube_map = 0x8514u, texture_target = 0x1006u;
constexpr std::uint32_t invalid_enum = 0x0500u, invalid_value = 0x0501u, invalid_operation = 0x0502u;
constexpr std::uint32_t invalid_value_kind = 1u, invalid_operation_kind = 2u;

struct Driver {
    std::uint32_t target[16] = {};
    bool          named[16] = {};
    bool          query_refused = false;
    std::uint32_t error = 0u;
    std::uint32_t queried = 0u;
    std::uint32_t bound[16] = {};
    std::uint32_t binds = 0u;
    std::uint32_t last_bound_target = 0u;
    GLuint        last_bound = 0u;
    GLenum        asked_binding = 0u;
    GLint         previous = 0;
};

Driver driver;

GLenum take_error()
{ const std::uint32_t error = driver.error;
  driver.error = 0u;
  return error; }

void raise(std::uint32_t error)
{ if (driver.error == 0u) driver.error = error; }

void texture_parameter(GLuint texture, GLenum pname, GLint *value)
{ driver.queried++;
  if (driver.query_refused || pname != texture_target) { raise(invalid_enum); return; }
  if (texture >= 16u || driver.target[texture] == 0u) { raise(invalid_operation); return; }
  *value = static_cast<GLint>(driver.target[texture]); }

GLboolean is_texture(GLuint texture)
{ return texture < 16u && driver.named[texture] ? 1u : 0u; }

void bind_texture(GLenum target, GLuint texture)
{ driver.binds++;
  if (texture != 0u && (texture >= 16u || driver.target[texture] != target)) { raise(invalid_operation); return; }
  driver.last_bound_target = target;
  driver.last_bound = texture; }

void integer(GLenum pname, GLint *value)
{ driver.asked_binding = pname;
  *value = driver.previous; }

struct Rig {
    av::glproto::RealGl gl;
    GlErrorWord         word;
    GlErrorQueue        errors{gl, word};
    GlTextureTargets    targets{gl, errors};

    Rig()
    { driver = Driver{};
      gl.glGetError = take_error;
      gl.glGetTextureParameteriv = texture_parameter;
      gl.glIsTexture = is_texture;
      gl.glBindTexture = bind_texture;
      gl.glGetIntegerv = integer; }

    void make(GLuint texture, std::uint32_t target)
    { driver.named[texture] = true;
      driver.target[texture] = target; }
};

}

TEST(gl_texture_targets, the_target_is_the_one_the_driver_holds_for_the_name_when_asked)
{ Rig rig;
  rig.make(3u, texture_cube_map);
  rig.make(4u, texture_2d_array);
  CHECK_EQ(rig.targets.target_of(3u), texture_cube_map);
  CHECK_EQ(rig.targets.target_of(4u), texture_2d_array);
  CHECK_EQ(driver.queried, 2u);
  CHECK_EQ(driver.binds, 0u);
  CHECK(rig.errors.invariants_hold()); }

TEST(gl_texture_targets, a_name_a_sibling_deleted_and_made_again_answers_its_new_target)
{ Rig rig;
  rig.make(3u, texture_2d);
  CHECK_EQ(rig.targets.target_of(3u), texture_2d);
  rig.make(3u, texture_cube_map);
  CHECK_EQ(rig.targets.target_of(3u), texture_cube_map);
  driver.named[3u] = false;
  driver.target[3u] = 0u;
  CHECK_EQ(rig.targets.target_of(3u), 0u); }

TEST(gl_texture_targets, texture_zero_has_no_target_and_asks_the_driver_nothing)
{ Rig rig;
  CHECK_EQ(rig.targets.target_of(0u), 0u);
  CHECK_EQ(driver.queried, 0u);
  CHECK_EQ(driver.binds, 0u); }

TEST(gl_texture_targets, a_name_the_driver_refuses_has_no_target_and_its_error_never_reaches_the_guest)
{ Rig rig;
  driver.error = invalid_value;
  CHECK_EQ(rig.targets.target_of(9u), 0u);
  CHECK_EQ(driver.binds, 0u);
  CHECK_EQ(rig.word.count(invalid_value_kind), 1u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 0u);
  CHECK_EQ(driver.error, 0u); }

TEST(gl_texture_targets, a_driver_that_refuses_the_query_is_asked_by_binding_and_its_binding_is_given_back)
{ Rig rig;
  driver.query_refused = true;
  rig.make(5u, texture_cube_map);
  rig.make(8u, texture_cube_map);
  driver.previous = 8;
  CHECK_EQ(rig.targets.target_of(5u), texture_cube_map);
  CHECK_EQ(driver.last_bound_target, texture_cube_map);
  CHECK_EQ(driver.last_bound, 8u);
  CHECK_EQ(driver.asked_binding, texture_binding_cube_map);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 0u);
  CHECK_EQ(rig.word.count(0u), 0u);
  CHECK_EQ(driver.error, 0u); }

TEST(gl_texture_targets, a_name_that_is_no_texture_yet_is_never_bound_so_probing_never_gives_it_a_target)
{ Rig rig;
  driver.query_refused = true;
  CHECK_EQ(rig.targets.target_of(6u), 0u);
  CHECK_EQ(driver.binds, 0u);
  driver.named[6u] = true;
  driver.target[6u] = 0x9999u;
  CHECK_EQ(rig.targets.target_of(6u), 0u);
  CHECK(driver.binds >= 10u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 0u); }

TEST(gl_texture_targets, a_driver_without_the_query_or_the_binding_entry_points_knows_no_target)
{ Rig rig;
  rig.make(3u, texture_2d);
  rig.gl.glGetTextureParameteriv = nullptr;
  CHECK_EQ(rig.targets.target_of(3u), texture_2d);
  rig.gl.glBindTexture = nullptr;
  CHECK_EQ(rig.targets.target_of(3u), 0u);
  rig.gl.glBindTexture = bind_texture;
  rig.gl.glIsTexture = nullptr;
  CHECK_EQ(rig.targets.target_of(3u), 0u);
  rig.gl.glIsTexture = is_texture;
  rig.gl.glGetIntegerv = nullptr;
  CHECK_EQ(rig.targets.target_of(3u), 0u); }
