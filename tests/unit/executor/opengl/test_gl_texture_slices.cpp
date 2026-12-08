#include "core/log/driver_log.hpp"
#include "executor/eventfd_wake.hpp"
#include "executor/opengl/gl_batch_progress.hpp"
#include "executor/opengl/gl_error_queue.hpp"
#include "executor/opengl/gl_memory_objects.hpp"
#include "executor/opengl/gl_texture_slices.hpp"
#include "executor/opengl/gl_texture_targets.hpp"
#include "executor/shim/gl_dma_buf_images.hpp"
#include "executor/shim/gl_host_import.hpp"
#include "executor/shim/gl_native_fences.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"
#include "proto/submission/gl_error_word.hpp"

#include <cstdint>

using av::GlBatchProgress;
using av::GlDmaBufImages;
using av::GlErrorQueue;
using av::GlErrorWord;
using av::GlHostImport;
using av::GlMemoryObjects;
using av::GlTextureSlices;

namespace {

constexpr GLenum texture_2d = 0x0DE1u;
constexpr GLenum texture_binding_2d = 0x8069u;
constexpr GLenum texture_cube_map = 0x8513u;
constexpr GLenum texture_3d = 0x806Fu;
constexpr GLenum rgba8 = 0x8058u;
constexpr GLenum dxt5 = 0x83F3u;
constexpr std::uint32_t invalid_operation = 0x0502u;
constexpr GLenum already_signalled = 0x911Au;
constexpr GLenum timeout_expired = 0x911Bu;

std::uintptr_t next_sync = 0x1000u;
std::uint32_t  signalled_through = 0u;
std::uint32_t  driver_error = 0u;
std::uint32_t  error_on_store = 0u;
std::uint32_t  stored = 0u;
GLuint         stored_memory = 0u;
GLuint64       stored_offset = 0u;
GLint          bound_texture = 0;
GLenum         asked_binding = 0u;
std::uint32_t  viewed = 0u;
GLuint         viewed_original = 0u;
std::uint32_t  texture_target_of[16] = {};

GLsync make_sync(GLenum, GLbitfield)
{
    next_sync += 0x10u;
    return reinterpret_cast<GLsync>(next_sync);
}

GLenum wait_sync(GLsync sync, GLbitfield, GLuint64)
{
    return reinterpret_cast<std::uintptr_t>(sync) <= 0x1000u + 0x10u * signalled_through ? already_signalled
                                                                                       : timeout_expired;
}

void delete_sync(GLsync) {}

GLenum read_error()
{
    const std::uint32_t error = driver_error;
    driver_error = 0u;
    return error;
}

void note_store(GLuint memory, GLuint64 offset)
{
    stored++;
    stored_memory = memory;
    stored_offset = offset;
    driver_error = error_on_store;
}

void tex_storage_2d(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLuint memory, GLuint64 offset)
{
    note_store(memory, offset);
}

void tex_storage_2d_ms(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean, GLuint memory, GLuint64 offset)
{
    note_store(memory, offset);
}

void tex_storage_3d(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei, GLuint memory, GLuint64 offset)
{
    note_store(memory, offset);
}

void tex_storage_1d(GLenum, GLsizei, GLenum, GLsizei, GLuint memory, GLuint64 offset) { note_store(memory, offset); }

void tex_storage_3d_ms(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei, GLboolean, GLuint memory, GLuint64 offset)
{
    note_store(memory, offset);
}

void texture_storage_2d(GLuint, GLsizei, GLenum, GLsizei, GLsizei, GLuint memory, GLuint64 offset)
{
    note_store(memory, offset);
}

void integer(GLenum pname, GLint *value)
{
    asked_binding = pname;
    *value = bound_texture;
}

void texture_parameter(GLuint texture, GLenum, GLint *value)
{
    if (texture >= 16u || texture_target_of[texture] == 0u) {
        driver_error = invalid_operation;
        return;
    }
    *value = static_cast<GLint>(texture_target_of[texture]);
}

void texture_view(GLuint, GLenum, GLuint original, GLenum, GLuint, GLuint, GLuint, GLuint)
{
    viewed++;
    viewed_original = original;
    driver_error = error_on_store;
}

struct Rig {
    av::MockPlatform       platform;
    av::glproto::RealGl    gl;
    GlErrorWord            word;
    GlErrorQueue           errors{gl, word};
    GlHostImport           import;
    av::GlNativeFences     natives;
    av::EventfdWake        wake;
    GlBatchProgress        progress{gl, natives, wake};
    GlMemoryObjects        memories{platform, progress};
    GlDmaBufImages         images{platform};
    av::GlTextureTargets   targets{gl, errors};
    GlTextureSlices        slices{gl, memories, images, errors, targets};

    Rig()
    {
        next_sync = 0x1000u;
        signalled_through = 0u;
        driver_error = 0u;
        error_on_store = 0u;
        stored = 0u;
        bound_texture = 0;
        asked_binding = 0u;
        viewed = 0u;
        for (std::uint32_t &target : texture_target_of) target = 0u;
        texture_target_of[5] = texture_2d;
        gl.glGetTextureParameteriv = texture_parameter;
        gl.glFenceSync = make_sync;
        gl.glClientWaitSync = wait_sync;
        gl.glDeleteSync = delete_sync;
        gl.glGetError = read_error;
        gl.glGetIntegerv = integer;
        gl.glTexStorageMem1DEXT = tex_storage_1d;
        gl.glTexStorageMem2DEXT = tex_storage_2d;
        gl.glTexStorageMem2DMultisampleEXT = tex_storage_2d_ms;
        gl.glTexStorageMem3DEXT = tex_storage_3d;
        gl.glTexStorageMem3DMultisampleEXT = tex_storage_3d_ms;
        gl.glTextureStorageMem2DEXT = texture_storage_2d;
        gl.glTextureStorageMem1DEXT = tex_storage_1d;
        gl.glTextureStorageMem2DMultisampleEXT = tex_storage_2d_ms;
        gl.glTextureStorageMem3DEXT = tex_storage_3d;
        gl.glTextureStorageMem3DMultisampleEXT = tex_storage_3d_ms;
        gl.glTextureView = texture_view;
    }
};

}

TEST(gl_texture_slices, installing_hooks_every_texture_storage_entry_and_the_deletion_ahead_of_the_driver)
{ Rig rig;
  rig.slices.install();
  CHECK(rig.gl.av_texture_user == &rig.slices);
  CHECK(rig.gl.av_hook_glTexStorageMem1DEXT != nullptr);
  CHECK(rig.gl.av_hook_glTexStorageMem2DEXT != nullptr);
  CHECK(rig.gl.av_hook_glTexStorageMem2DMultisampleEXT != nullptr);
  CHECK(rig.gl.av_hook_glTexStorageMem3DEXT != nullptr);
  CHECK(rig.gl.av_hook_glTexStorageMem3DMultisampleEXT != nullptr);
  CHECK(rig.gl.av_hook_glTextureStorageMem1DEXT != nullptr);
  CHECK(rig.gl.av_hook_glTextureStorageMem2DEXT != nullptr);
  CHECK(rig.gl.av_hook_glTextureStorageMem2DMultisampleEXT != nullptr);
  CHECK(rig.gl.av_hook_glTextureStorageMem3DEXT != nullptr);
  CHECK(rig.gl.av_hook_glTextureStorageMem3DMultisampleEXT != nullptr);
  CHECK(rig.gl.av_hook_glDeleteTextures != nullptr);
  CHECK(rig.gl.av_hook_glTextureView != nullptr); }

TEST(gl_texture_slices, a_texture_stored_in_a_memory_is_placed_and_the_driver_is_told_the_same)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  bound_texture = 5;
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 16, 16, 7u, 0x1000u));
  CHECK_EQ(asked_binding, texture_binding_2d);
  CHECK_EQ(stored, 1u);
  CHECK_EQ(stored_memory, 7u);
  CHECK_EQ(stored_offset, 0x1000u);
  CHECK_EQ(rig.memories.textured(), 1u);
  CHECK_EQ(rig.word.count(1u), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_texture_slices, a_storage_whose_footprint_leaves_the_memory_is_an_invalid_value_and_never_reaches_the_driver)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  bound_texture = 5;
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 64, 64, 7u, 0u));
  CHECK_EQ(stored, 1u);
  stored = 0u;
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 64, 65, 7u, 0u));
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 64, 64, 7u, 4u));
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 8, 8, 9u, 0u));
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 0, rgba8, 8, 8, 7u, 0u));
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, -8, 8, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.word.count(1u), 5u);
  CHECK_EQ(rig.memories.textured(), 1u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_texture_slices, every_storage_entry_is_bounded_by_its_own_dimensions_levels_samples_and_target)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x1000u), av::Status::ok);
  bound_texture = 5;
  CHECK(!rig.slices.on_tex_storage_mem_1d(0x0DE0u, 1, rgba8, 2048, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK(!rig.slices.on_tex_storage_mem_2d_multisample(0x9100u, 4, rgba8, 32, 16, 1u, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK(!rig.slices.on_tex_storage_mem_3d(texture_3d, 1, rgba8, 16, 16, 8, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK(!rig.slices.on_tex_storage_mem_3d_multisample(0x9102u, 3, rgba8, 8, 8, 8, 1u, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_cube_map, 1, rgba8, 16, 16, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 5, rgba8, 16, 16, 7u, 0u));
  CHECK_EQ(stored, 1u);
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, dxt5, 64, 64, 7u, 0u));
  CHECK_EQ(stored, 2u);
  CHECK_EQ(rig.word.count(1u), 5u); }

TEST(gl_texture_slices, a_format_wider_than_a_byte_a_texel_or_one_that_cannot_be_sized_never_reaches_the_driver_past_its_memory)
{ Rig rig;
  constexpr GLenum luminance_alpha32f = 0x8819u, unsized_rgba = 0x1908u;
  CHECK_EQ(rig.memories.add(7u, 64u * 64u), av::Status::ok);
  bound_texture = 5;
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, luminance_alpha32f, 64, 64, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_2d(5u, 1, luminance_alpha32f, 64, 64, 7u, 0u));
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, unsized_rgba, 64, 64, 7u, 0u));
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, unsized_rgba, 1, 1, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.word.count(1u), 4u);
  CHECK_EQ(rig.memories.textured(), 0u);
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, luminance_alpha32f, 16, 32, 7u, 0u));
  CHECK_EQ(stored, 1u);
  CHECK_EQ(rig.memories.textured(), 1u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_texture_slices, a_memory_shared_only_as_an_image_never_reaches_the_driver_as_storage_and_is_an_invalid_operation)
{ Rig rig;
  CHECK_EQ(rig.memories.add_image_only(7u, 0x100000u), av::Status::ok);
  bound_texture = 5;
  CHECK(!rig.slices.on_tex_storage_mem_1d(0x0DE0u, 1, rgba8, 16, 7u, 0u));
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 16, 16, 7u, 0u));
  CHECK(!rig.slices.on_tex_storage_mem_2d_multisample(0x9100u, 4, rgba8, 16, 16, 1u, 7u, 0u));
  CHECK(!rig.slices.on_tex_storage_mem_3d(texture_3d, 1, rgba8, 16, 16, 4, 7u, 0u));
  CHECK(!rig.slices.on_tex_storage_mem_3d_multisample(0x9102u, 4, rgba8, 8, 8, 8, 1u, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_1d(5u, 1, rgba8, 16, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_2d(5u, 1, rgba8, 16, 16, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_2d(5u, 2, rgba8, 16, 16, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_2d_multisample(5u, 4, rgba8, 16, 16, 1u, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_3d(5u, 1, rgba8, 16, 16, 4, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_3d_multisample(5u, 4, rgba8, 8, 8, 8, 1u, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.word.count(2u), 11u);
  CHECK_EQ(rig.word.count(1u), 0u);
  CHECK_EQ(rig.memories.textured(), 0u);
  CHECK_EQ(rig.memories.add(8u, 0x100000u), av::Status::ok);
  CHECK(!rig.slices.on_texture_storage_mem_2d(5u, 1, rgba8, 16, 16, 8u, 0u));
  CHECK_EQ(stored, 1u);
  CHECK_EQ(rig.memories.textured(), 1u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_texture_slices, a_target_that_is_not_storage_or_has_no_texture_bound_is_left_to_the_driver_to_judge)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x1000u), av::Status::ok);
  bound_texture = 5;
  CHECK(rig.slices.on_tex_storage_mem_2d(0x8064u, 1, rgba8, 4096, 4096, 7u, 0u));
  bound_texture = 0;
  CHECK(rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 4096, 4096, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.memories.textured(), 0u); }

TEST(gl_texture_slices, a_named_texture_is_bounded_by_the_target_the_driver_holds_for_it)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  const GLuint flat = 3u, cube = 4u;
  texture_target_of[flat] = texture_2d;
  texture_target_of[cube] = texture_cube_map;
  CHECK(!rig.slices.on_texture_storage_mem_2d(flat, 1, rgba8, 32, 32, 7u, 0u));
  CHECK_EQ(stored, 1u);
  CHECK_EQ(rig.memories.textured(), 1u);
  CHECK(!rig.slices.on_texture_storage_mem_2d(cube, 1, rgba8, 32, 32, 7u, 0u));
  CHECK_EQ(stored, 1u);
  CHECK_EQ(rig.word.count(1u), 1u);
  CHECK_EQ(rig.word.count(2u), 0u); }

TEST(gl_texture_slices, a_name_a_sibling_context_made_again_as_a_cube_map_is_bounded_by_all_six_faces)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 4u << 20), av::Status::ok);
  texture_target_of[3] = texture_2d;
  CHECK(!rig.slices.on_texture_storage_mem_2d(3u, 1, rgba8, 1024, 1024, 7u, 0u));
  CHECK_EQ(stored, 1u);
  texture_target_of[3] = texture_cube_map;
  CHECK(!rig.slices.on_texture_storage_mem_2d(3u, 1, rgba8, 1024, 1024, 7u, 0u));
  CHECK_EQ(stored, 1u);
  CHECK_EQ(rig.word.count(1u), 1u); }

TEST(gl_texture_slices, an_array_stored_through_the_3d_entry_is_bounded_by_its_layers_on_every_level)
{ Rig rig;
  constexpr GLenum texture_2d_array = 0x8C1Au;
  CHECK_EQ(rig.memories.add(7u, 0x5000u), av::Status::ok);
  texture_target_of[6] = texture_3d;
  texture_target_of[7] = texture_2d_array;
  CHECK(!rig.slices.on_texture_storage_mem_3d(6u, 5, rgba8, 16, 16, 16, 7u, 0u));
  CHECK_EQ(stored, 1u);
  CHECK(!rig.slices.on_texture_storage_mem_3d(7u, 5, rgba8, 16, 16, 16, 7u, 0u));
  CHECK_EQ(stored, 1u);
  CHECK_EQ(rig.word.count(1u), 1u); }

TEST(gl_texture_slices, a_named_texture_the_driver_knows_no_target_for_is_an_invalid_operation_and_never_reaches_the_driver)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x100000u), av::Status::ok);
  CHECK(!rig.slices.on_texture_storage_mem_1d(9u, 1, rgba8, 16, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_2d(9u, 1, rgba8, 16, 16, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_2d_multisample(9u, 4, rgba8, 16, 16, 1u, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_3d(9u, 1, rgba8, 16, 16, 4, 7u, 0u));
  CHECK(!rig.slices.on_texture_storage_mem_3d_multisample(9u, 4, rgba8, 8, 8, 8, 1u, 7u, 0u));
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.word.count(2u), 5u);
  CHECK_EQ(rig.word.count(1u), 0u);
  CHECK_EQ(rig.memories.textured(), 0u); }

TEST(gl_texture_slices, an_error_the_driver_raises_storing_a_texture_is_recorded_and_places_nothing)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  bound_texture = 5;
  error_on_store = invalid_operation;
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 16, 16, 7u, 0u));
  CHECK_EQ(rig.word.count(2u), 1u);
  CHECK_EQ(rig.memories.textured(), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_texture_slices, deleting_a_texture_leaves_its_memory_and_a_deleted_memory_waits_for_its_last_texture)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  bound_texture = 5;
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 16, 16, 7u, 0u));
  bound_texture = 6;
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 16, 16, 7u, 0x1000u));
  CHECK_EQ(rig.memories.textured(), 2u);
  rig.memories.retire(7u);
  rig.progress.fence();
  signalled_through = 1u;
  CHECK(!rig.progress.settle());
  rig.memories.reclaim(rig.import);
  CHECK(rig.memories.holds(7u));
  const GLuint first[] = {5u, 99u};
  CHECK(rig.slices.on_delete_textures(2, first));
  rig.memories.reclaim(rig.import);
  CHECK(rig.memories.holds(7u));
  const GLuint second[] = {6u};
  CHECK(rig.slices.on_delete_textures(1, second));
  CHECK(rig.slices.on_delete_textures(1, nullptr));
  CHECK(rig.slices.on_delete_textures(-1, second));
  rig.progress.fence();
  signalled_through = 2u;
  CHECK(!rig.progress.settle());
  rig.memories.reclaim(rig.import);
  CHECK(!rig.memories.holds(7u));
  CHECK_EQ(rig.memories.textured(), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_texture_slices, a_view_of_a_placed_texture_keeps_the_memory_after_the_original_is_deleted)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  bound_texture = 5;
  CHECK(!rig.slices.on_tex_storage_mem_2d(texture_2d, 1, rgba8, 16, 16, 7u, 0u));
  CHECK(!rig.slices.on_texture_view(8u, texture_2d, 5u, rgba8, 0u, 1u, 0u, 1u));
  CHECK_EQ(viewed, 1u);
  CHECK_EQ(viewed_original, 5u);
  CHECK_EQ(rig.memories.textured(), 2u);
  const GLuint original[] = {5u};
  CHECK(rig.slices.on_delete_textures(1, original));
  CHECK_EQ(rig.memories.textured(), 1u);
  rig.memories.retire(7u);
  rig.progress.fence();
  signalled_through = 1u;
  CHECK(!rig.progress.settle());
  rig.memories.reclaim(rig.import);
  CHECK(rig.memories.holds(7u));
  CHECK(!rig.slices.on_texture_view(9u, texture_2d, 77u, rgba8, 0u, 1u, 0u, 1u));
  CHECK_EQ(rig.memories.textured(), 1u);
  error_on_store = invalid_operation;
  CHECK(!rig.slices.on_texture_view(10u, texture_2d, 8u, rgba8, 0u, 1u, 0u, 1u));
  CHECK_EQ(rig.memories.textured(), 1u);
  CHECK_EQ(rig.word.count(2u), 1u);
  const GLuint view[] = {8u};
  CHECK(rig.slices.on_delete_textures(1, view));
  rig.progress.fence();
  signalled_through = 2u;
  CHECK(!rig.progress.settle());
  rig.memories.reclaim(rig.import);
  CHECK(!rig.memories.holds(7u));
  CHECK(rig.memories.invariants_hold()); }
