#include "executor/opengl/gl_buffer_bindings.hpp"
#include "executor/opengl/gl_error_queue.hpp"
#include "executor/opengl/gl_store_book.hpp"
#include "executor/opengl/gl_texture_targets.hpp"
#include "executor/opengl/gl_group_books.hpp"
#include "executor/opengl/gl_vram_books.hpp"
#include "executor/opengl/gl_vram_guard.hpp"
#include "proto/generated/opengl/gl_sizes.h"
#include "executor/host_ram_ledger.hpp"
#include "harness/executor/fake_memory_gauge.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"
#include "proto/submission/gl_error_word.hpp"

#include <cstdint>
#include <initializer_list>

using av::GlVramGuard;
using namespace av::glproto;

namespace {

constexpr std::uint64_t mib = 1ull << 20;
constexpr std::uint32_t array_buffer = 0x8892u;
constexpr std::uint32_t texture_2d = 0x0DE1u, texture_2d_binding = 0x8069u;
constexpr std::uint32_t rgba8 = 0x8058u;
constexpr std::uint32_t invalid_enum_kind = 0u, out_of_memory_kind = 5u;
constexpr std::uint32_t texture_buffer = 0x8C2Au, parameter_buffer = 0x80EEu;

struct Bindings {
    std::uint32_t binding[8] = {};
    std::int32_t  name[8] = {};
    std::uint32_t used = 0u;
};

Bindings bindings;

std::uint32_t texture_target_of[16] = {};
std::uint32_t sparse_texture = 0u;
std::uint32_t sparse_asked = 0u;
bool          host_lists_sparse = true;
std::uint32_t pending_error = 0u;
std::int32_t  unit_texture[8] = {};

constexpr std::uint32_t texture_sparse = 0x91A6u, texture0 = 0x84C0u, active_texture = 0x84E0u;
constexpr std::uint32_t texture_cube_map = 0x8513u, cube_map_binding = 0x8514u, positive_x = 0x8515u;

// What the driver holds for a texture: its state and the size and format of its base level.
struct Described {
    bool         immutable = false;
    std::int32_t base = 0, top = 1000;
    std::int32_t width = 0, height = 0, depth = 0, format = 0;
};

Described described[16];

GLint parameter_of(std::uint32_t texture, GLenum pname)
{ switch (pname) {
  case texture_sparse: sparse_asked++; return texture == sparse_texture ? 1 : 0;
  case 0x912Fu: return described[texture].immutable ? 1 : 0;
  case 0x813Cu: return described[texture].base;
  case 0x813Du: return described[texture].top;
  default: return static_cast<GLint>(texture_target_of[texture]);
  } }

GLint level_parameter_of(std::uint32_t texture, GLint level, GLenum pname)
{ const Described &texel = described[texture];
  if (level != texel.base) return 0;
  switch (pname) {
  case 0x1000u: return texel.width;
  case 0x1001u: return texel.height;
  case 0x8071u: return texel.depth;
  case 0x1003u: return texel.format;
  default: return 0;
  } }

void fake_texture_parameter(GLuint texture, GLenum pname, GLint *value)
{ if (texture >= 16u || texture_target_of[texture] == 0u) { pending_error = 0x0502u; return; }
  *value = parameter_of(texture, pname); }

void fake_texture_level_parameter(GLuint texture, GLint level, GLenum pname, GLint *value)
{ if (texture >= 16u || texture_target_of[texture] == 0u) { pending_error = 0x0502u; return; }
  *value = level_parameter_of(texture, level, pname); }

GLenum fake_get_error()
{ const std::uint32_t error = pending_error;
  pending_error = 0u;
  return error; }

void bind(std::uint32_t binding, std::int32_t name)
{ for (std::uint32_t i = 0u; i < bindings.used; i++)
      if (bindings.binding[i] == binding) { bindings.name[i] = name; return; }
  bindings.binding[bindings.used] = binding;
  bindings.name[bindings.used++] = name; }

void fake_get_integerv(GLenum pname, GLint *data)
{ *data = 0;
  if (pname == 0x821Du) { *data = host_lists_sparse ? 2 : 1; return; }
  for (std::uint32_t i = 0u; i < bindings.used; i++)
      if (bindings.binding[i] == pname) *data = bindings.name[i]; }

const GLubyte *fake_get_stringi(GLenum, GLuint index)
{ const char *const name = index == 0u ? "GL_ARB_sparse_buffer" : "GL_ARB_sparse_texture";
  return reinterpret_cast<const GLubyte *>(name); }

void fake_tex_parameter(GLenum target, GLenum pname, GLint *value)
{ GLint bound = 0;
  fake_get_integerv(target == texture_2d ? texture_2d_binding : target == texture_cube_map ? cube_map_binding : 0u, &bound);
  if (bound <= 0 || bound >= 16) { pending_error = 0x0500u; return; }
  *value = parameter_of(static_cast<std::uint32_t>(bound), pname); }

// As the driver answers it, a cube map's image is named by its face and never by GL_TEXTURE_CUBE_MAP.
void fake_tex_level_parameter(GLenum target, GLint level, GLenum pname, GLint *value)
{ GLint bound = 0;
  fake_get_integerv(target == texture_2d ? texture_2d_binding : target == positive_x ? cube_map_binding : 0u, &bound);
  if (bound <= 0 || bound >= 16) { pending_error = 0x0500u; return; }
  *value = level_parameter_of(static_cast<std::uint32_t>(bound), level, pname); }

void fake_active_texture(GLenum unit)
{ if (unit < texture0 || unit >= texture0 + 8u) { pending_error = 0x0500u; return; }
  bind(active_texture, static_cast<std::int32_t>(unit));
  bind(texture_2d_binding, unit_texture[unit - texture0]); }

class Rig {
public:
    Rig() : blocks_(), gl_(), store_blocks_(), stores_(store_blocks_), bindings_(blocks_, gl_, stores_), word_(),
            queue_(gl_, word_), targets_(gl_, queue_), ledger_(), guard_(blocks_, gl_, bindings_, queue_, targets_, stores_)
    { bindings = Bindings{};
      for (std::uint32_t &target : texture_target_of) target = 0u;
      for (std::int32_t &texture : unit_texture) texture = 0;
      for (Described &texture : described) texture = Described{};
      sparse_texture = 0u;
      sparse_asked = 0u;
      host_lists_sparse = true;
      pending_error = 0u;
      gl_.glGetIntegerv = fake_get_integerv;
      gl_.glGetStringi = fake_get_stringi;
      gl_.glGetTexParameteriv = fake_tex_parameter;
      gl_.glActiveTexture = fake_active_texture;
      gl_.glGetTextureParameteriv = fake_texture_parameter;
      gl_.glGetTextureLevelParameteriv = fake_texture_level_parameter;
      gl_.glGetTexLevelParameteriv = fake_tex_level_parameter;
      gl_.glGetError = fake_get_error;
      ledger_.learn(2048 * mib);
      guard_.bind(&ledger_, nullptr);
      guard_.install(); }

    bool run(std::uint32_t command, std::initializer_list<std::uint64_t> args) { return judged(command, args, 0u); }

    // What the generated decoder does: the guard admits the command, the driver runs it and may refuse it, and the
    // guard settles it.
    bool judged(std::uint32_t command, std::initializer_list<std::uint64_t> args, std::uint32_t verdict)
    { if (!admit(command, args)) return false;
      if (verdict != 0u) pending_error = verdict;
      gl_.av_vram_settle(gl_.av_vram_user);
      return true; }

    bool admit(std::uint32_t command, std::initializer_list<std::uint64_t> args)
    { std::uint64_t padded[12] = {};
      std::uint32_t at = 0u;
      for (const std::uint64_t value : args) padded[at++] = value;
      return gl_.av_vram_hook(gl_.av_vram_user, command, padded); }

    void bind_buffer(std::uint32_t target, std::int32_t name)
    { bind(av::glproto::buffer_target_binding(target), name);
      bindings_.bind(target, static_cast<std::uint32_t>(name)); }
    av::FailingBlocks &blocks() { return blocks_; }
    RealGl            &gl() { return gl_; }
    av::GlErrorWord   &word() { return word_; }
    av::VramLedger    &ledger() { return ledger_; }
    GlVramGuard       &guard() { return guard_; }
    av::FailingBlocks &store_blocks() { return store_blocks_; }
    av::GlStoreBook   &stores() { return stores_; }

private:
    av::FailingBlocks    blocks_;
    RealGl               gl_;
    av::FailingBlocks    store_blocks_;
    av::GlStoreBook      stores_;
    av::GlBufferBindings bindings_;
    av::GlErrorWord      word_;
    av::GlErrorQueue     queue_;
    av::GlTextureTargets targets_;
    av::VramLedger       ledger_;
    GlVramGuard          guard_;
};

}

TEST(gl_vram_guard, installing_puts_the_guard_in_front_of_every_allocating_command)
{ Rig rig;
  CHECK(rig.gl().av_vram_hook != nullptr);
  CHECK(rig.gl().av_vram_user == &rig.guard());
  CHECK_EQ(kVramCommands, 63u);
  CHECK(kVramLayouts[kVram_glGenerateMipmap].act == VramAct::mipmaps);
  CHECK(kVramLayouts[kVram_glGenerateTextureMipmap].act == VramAct::mipmaps);
  CHECK(kVramLayouts[kVram_glGenerateTextureMipmapEXT].act == VramAct::mipmaps);
  CHECK(kVramLayouts[kVram_glGenerateMultiTexMipmapEXT].act == VramAct::mipmaps);
  CHECK(kVramLayouts[kVram_glCopyTexImage2D].act == VramAct::image);
  CHECK(kVramLayouts[kVram_glTextureImage2DEXT].act == VramAct::image);
  CHECK(kVramLayouts[kVram_glMultiTexImage3DEXT].act == VramAct::image);
  CHECK(kVramLayouts[kVram_glCompressedTextureImage2DEXT].act == VramAct::compressed);
  CHECK(kVramLayouts[kVram_glTextureStorage3DMultisampleEXT].act == VramAct::storage);
  CHECK(kVramLayouts[kVram_glNamedRenderbufferStorageMultisampleCoverageEXT].act == VramAct::renderbuffer);
  CHECK(kVramLayouts[kVram_glDeleteRenderbuffers].act == VramAct::forget_renderbuffers);
  CHECK_EQ(kVramLayouts[kVram_glCopyTexImage2D].at[kVramObject], kVramNone);
  CHECK_EQ(kVramLayouts[kVram_glCopyTexImage2D].at[kVramWidth], 5u); }

TEST(gl_vram_guard, a_command_the_generator_charges_nothing_for_is_refused_rather_than_let_through_uncharged)
{ Rig rig;
  CHECK(!rig.run(kVramCommands, {array_buffer, mib}));
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  CHECK_EQ(rig.ledger().used(), 0u); }

TEST(gl_vram_guard, a_level_copied_from_the_framebuffer_is_charged_like_one_specified_with_pixels)
{ Rig rig;
  bind(texture_2d_binding, 5);
  CHECK(rig.run(kVram_glCopyTexImage2D, {texture_2d, 0, rgba8, 0, 0, 1024, 1024, 0}));
  CHECK_EQ(rig.ledger().used(), 4 * mib);
  constexpr std::uint32_t texture_1d = 0x0DE0u, texture_1d_binding = 0x8068u;
  bind(texture_1d_binding, 6);
  CHECK(rig.run(kVram_glCopyTexImage1D, {texture_1d, 0, rgba8, 0, 0, 1024, 0}));
  CHECK_EQ(rig.ledger().used(), 4 * mib + 4096u);
  CHECK(!rig.run(kVram_glCopyTexImage2D, {texture_2d, 0, 0x8814u, 0, 0, 16384, 16384, 0}));
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  CHECK_EQ(rig.ledger().used(), 4 * mib + 4096u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_direct_state_access_image_is_charged_to_the_texture_it_names_or_the_unit_it_names)
{ Rig rig;
  CHECK(rig.run(kVram_glTextureImage2DEXT, {3, texture_2d, 0, rgba8, 1024, 1024, 0, 0, 0, 0}));
  CHECK(rig.run(kVram_glCopyTextureImage2DEXT, {4, texture_2d, 0, rgba8, 0, 0, 512, 512, 0}));
  CHECK(rig.run(kVram_glCompressedTextureImage2DEXT, {5, texture_2d, 0, 0x83F1u, 256, 256, 0, 32768, 0}));
  CHECK_EQ(rig.ledger().used(), 5 * mib + 32768u);
  bind(active_texture, static_cast<std::int32_t>(texture0));
  unit_texture[2] = 7;
  CHECK(rig.run(kVram_glMultiTexImage2DEXT, {texture0 + 2u, texture_2d, 0, rgba8, 512, 512, 0, 0, 0, 0}));
  CHECK_EQ(rig.ledger().used(), 6 * mib + 32768u);
  CHECK(rig.run(kVram_glMultiTexImage2DEXT, {texture0 + 9u, texture_2d, 0, rgba8, 512, 512, 0, 0, 0, 0}));
  CHECK_EQ(rig.ledger().used(), 6 * mib + 32768u);
  GLint active = 0;
  fake_get_integerv(active_texture, &active);
  CHECK_EQ(active, static_cast<GLint>(texture0));
  CHECK(!rig.run(kVram_glTextureImage2DEXT, {8, texture_2d, 0, 0x8814u, 16384, 16384, 0, 0, 0, 0}));
  const std::uint32_t gone[] = {3, 4, 5, 7};
  CHECK(rig.run(kVram_glDeleteTextures, {4, reinterpret_cast<std::uintptr_t>(gone)}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK_EQ(pending_error, 0u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, direct_state_access_storage_and_renderbuffers_are_charged_by_the_name_they_give)
{ Rig rig;
  CHECK(rig.run(kVram_glTextureStorage2DEXT, {3, texture_2d, 1, rgba8, 1024, 1024}));
  CHECK(rig.run(kVram_glTextureStorage2DMultisampleEXT, {4, 0x9100u, 4, rgba8, 512, 512, 1}));
  CHECK(rig.run(kVram_glNamedRenderbufferStorageEXT, {5, rgba8, 1024, 1024}));
  CHECK(rig.run(kVram_glNamedRenderbufferStorageMultisampleEXT, {6, 2, rgba8, 512, 512}));
  CHECK(rig.run(kVram_glNamedRenderbufferStorageMultisampleCoverageEXT, {7, 8, 4, rgba8, 512, 512}));
  CHECK_EQ(rig.ledger().used(), 4 * mib + 4 * mib + 4 * mib + 2 * mib + 8 * mib);
  CHECK(!rig.run(kVram_glNamedRenderbufferStorageEXT, {8, 0x8814u, 16384, 16384}));
  const std::uint32_t renderbuffers[] = {5, 6, 7};
  CHECK(rig.run(kVram_glDeleteRenderbuffers, {3, reinterpret_cast<std::uintptr_t>(renderbuffers)}));
  CHECK_EQ(rig.ledger().used(), 8 * mib);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_buffer_that_fits_is_counted_and_one_past_the_cap_is_out_of_memory)
{ Rig rig;
  rig.bind_buffer(array_buffer, 3);
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 600 * mib}));
  CHECK_EQ(rig.ledger().used(), 600 * mib);
  rig.bind_buffer(array_buffer, 4);
  CHECK(!rig.run(kVram_glBufferData, {array_buffer, 500 * mib}));
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  CHECK_EQ(rig.ledger().used(), 600 * mib);
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 424 * mib}));
  CHECK_EQ(rig.ledger().used(), 1024 * mib);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, respecifying_a_buffer_replaces_its_size_in_both_directions)
{ Rig rig;
  rig.bind_buffer(array_buffer, 3);
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 800 * mib}));
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 100 * mib}));
  CHECK_EQ(rig.ledger().used(), 100 * mib);
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 1000 * mib}));
  CHECK_EQ(rig.ledger().used(), 1000 * mib);
  CHECK(!rig.run(kVram_glBufferData, {array_buffer, 1025 * mib}));
  CHECK_EQ(rig.ledger().used(), 1000 * mib); }

TEST(gl_vram_guard, a_respecification_the_driver_refuses_leaves_the_storage_it_kept_charged)
{ Rig rig;
  constexpr std::uint32_t invalid_operation = 0x0502u, static_draw = 0x88E4u;
  for (std::int32_t name = 3; name < 6; name++) {
      rig.bind_buffer(array_buffer, name);
      CHECK(rig.run(kVram_glBufferStorage, {array_buffer, 256 * mib, 0u, 0u}));
      CHECK(rig.judged(kVram_glBufferData, {array_buffer, 1u, 0u, static_draw}, invalid_operation));
  }
  CHECK_EQ(rig.ledger().used(), 768 * mib);
  CHECK_EQ(rig.word().count(2u), 3u);
  rig.bind_buffer(array_buffer, 6);
  CHECK(!rig.run(kVram_glBufferStorage, {array_buffer, 512 * mib, 0u, 0u}));
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_growth_the_driver_refuses_gives_back_what_it_took)
{ Rig rig;
  rig.bind_buffer(array_buffer, 3);
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 100 * mib, 0u, 0x88E4u}));
  CHECK(rig.judged(kVram_glBufferData, {array_buffer, 900 * mib, 0u, 0xDEADu}, 0x0500u));
  CHECK_EQ(rig.ledger().used(), 100 * mib);
  CHECK(rig.judged(kVram_glBufferData, {array_buffer, 900 * mib, 0u, 0x88E4u}, 0x0505u));
  CHECK_EQ(rig.ledger().used(), 100 * mib);
  CHECK_EQ(rig.word().count(invalid_enum_kind), 1u);
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  rig.bind_buffer(array_buffer, 4);
  CHECK(rig.judged(kVram_glBufferData, {array_buffer, 900 * mib, 0u, 0xDEADu}, 0x0500u));
  CHECK_EQ(rig.ledger().used(), 100 * mib);
  CHECK_EQ(rig.guard().objects(), 1u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_shrink_is_given_back_only_once_the_driver_has_kept_it)
{ Rig rig;
  rig.bind_buffer(array_buffer, 3);
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 800 * mib, 0u, 0x88E4u}));
  CHECK(rig.admit(kVram_glBufferData, {array_buffer, 100 * mib, 0u, 0x88E4u}));
  CHECK_EQ(rig.ledger().used(), 800 * mib);
  rig.gl().av_vram_settle(rig.gl().av_vram_user);
  CHECK_EQ(rig.ledger().used(), 100 * mib);
  CHECK(rig.admit(kVram_glBufferData, {array_buffer, 10 * mib, 0u, 0x88E4u}));
  CHECK(rig.admit(kVram_glBufferData, {array_buffer, 700 * mib, 0u, 0x88E4u}));
  CHECK_EQ(rig.ledger().used(), 700 * mib);
  CHECK(rig.guard().invariants_hold());
  CHECK(rig.admit(kVram_glBufferData, {array_buffer, 50 * mib, 0u, 0x88E4u}));
  CHECK_EQ(rig.ledger().used(), 100 * mib); }

TEST(gl_vram_guard, an_error_an_earlier_command_left_is_the_guests_and_not_the_drivers_verdict)
{ Rig rig;
  rig.bind_buffer(array_buffer, 3);
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 800 * mib, 0u, 0x88E4u}));
  pending_error = 0x0501u;
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 100 * mib, 0u, 0x88E4u}));
  CHECK_EQ(rig.ledger().used(), 100 * mib);
  CHECK_EQ(rig.word().count(1u), 1u);
  CHECK_EQ(pending_error, 0u);
  pending_error = 0x0501u;
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 100 * mib, 0u, 0x88E4u}));
  CHECK_EQ(pending_error, 0u);
  CHECK_EQ(rig.word().count(1u), 2u); }

TEST(gl_vram_guard, a_storage_the_driver_refuses_leaves_the_texture_s_storage_and_sparseness_as_they_were)
{ Rig rig;
  constexpr std::uint32_t r8 = 0x8229u, invalid_operation = 0x0502u;
  bind(texture_2d_binding, 5);
  CHECK(rig.run(kVram_glTexStorage2D, {texture_2d, 1u, rgba8, 8192u, 8192u}));
  CHECK(rig.judged(kVram_glTexStorage2D, {texture_2d, 1u, rgba8, 1u, 1u}, invalid_operation));
  CHECK(rig.judged(kVram_glTexImage2D, {texture_2d, 0u, rgba8, 1u, 1u, 0u, 0u, 0u, 0u}, invalid_operation));
  CHECK_EQ(rig.ledger().used(), 256 * mib);
  bind(texture_2d_binding, 6);
  sparse_texture = 6u;
  CHECK(rig.run(kVram_glTexStorage2D, {texture_2d, 1u, rgba8, 16384u, 16384u}));
  CHECK(rig.judged(kVram_glTexStorage2D, {texture_2d, 1u, r8, 16384u, 16384u}, invalid_operation));
  CHECK(rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 256u, 256u, 1u, 1u}));
  CHECK_EQ(rig.ledger().used(), 256 * mib + 256u * 256u * 4u);
  bind(texture_2d_binding, 7);
  sparse_texture = 7u;
  CHECK(rig.judged(kVram_glTexStorage2D, {texture_2d, 1u, rgba8, 16384u, 16384u}, 0x0500u));
  CHECK(rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 256u, 256u, 1u, 1u}));
  CHECK_EQ(rig.ledger().used(), 256 * mib + 256u * 256u * 4u);
  CHECK_EQ(rig.word().count(2u), 3u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_named_buffer_and_its_storage_variants_count_by_name)
{ Rig rig;
  CHECK(rig.run(kVram_glNamedBufferData, {7, 100 * mib}));
  CHECK(rig.run(kVram_glNamedBufferStorage, {8, 200 * mib}));
  CHECK(rig.run(kVram_glNamedBufferDataEXT, {9, 50 * mib}));
  CHECK(rig.run(kVram_glNamedBufferStorageEXT, {10, 50 * mib}));
  CHECK_EQ(rig.ledger().used(), 400 * mib);
  CHECK(!rig.run(kVram_glNamedBufferStorage, {11, 700 * mib}));
  const std::uint32_t gone[] = {7, 8};
  CHECK(rig.run(kVram_glDeleteBuffers, {2, reinterpret_cast<std::uintptr_t>(gone)}));
  CHECK_EQ(rig.ledger().used(), 100 * mib); }

TEST(gl_vram_guard, a_buffer_target_nothing_is_bound_to_or_a_negative_size_is_the_drivers_to_judge)
{ Rig fresh;
  CHECK(fresh.run(kVram_glBufferData, {array_buffer, 5000 * mib}));
  fresh.bind_buffer(array_buffer, 1);
  CHECK(fresh.run(kVram_glBufferData, {array_buffer, static_cast<std::uint64_t>(-1)}));
  CHECK_EQ(fresh.ledger().used(), 0u);
  CHECK_EQ(fresh.word().count(out_of_memory_kind), 0u); }

TEST(gl_vram_guard, a_store_into_no_buffer_target_cannot_be_accounted_and_never_reaches_the_driver)
{ Rig rig;
  rig.bind_buffer(array_buffer, 1);
  CHECK(!rig.run(kVram_glBufferData, {0x1234u, 5000 * mib}));
  CHECK(!rig.run(kVram_glBufferData, {0x9160u, 64 * 1024}));
  CHECK(!rig.run(kVram_glBufferStorage, {0x9160u, 64 * 1024}));
  CHECK_EQ(rig.word().count(invalid_enum_kind), 3u);
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, the_texture_and_parameter_buffers_are_counted_against_the_buffer_bound_to_them)
{ Rig rig;
  rig.bind_buffer(texture_buffer, 3);
  rig.bind_buffer(parameter_buffer, 4);
  CHECK(rig.run(kVram_glBufferData, {texture_buffer, 512 * mib}));
  CHECK(rig.run(kVram_glBufferStorage, {parameter_buffer, 256 * mib}));
  CHECK_EQ(rig.ledger().used(), 768 * mib);
  CHECK(!rig.run(kVram_glBufferData, {parameter_buffer, 600 * mib}));
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  CHECK(rig.run(kVram_glBufferData, {texture_buffer, 16 * mib}));
  CHECK_EQ(rig.ledger().used(), 272 * mib);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_texture_level_counts_its_texels_and_a_second_specification_replaces_it)
{ Rig rig;
  bind(texture_2d_binding, 5);
  CHECK(rig.run(kVram_glTexImage2D, {texture_2d, 0, rgba8, 1024, 1024, 0, 0, 0, 0}));
  CHECK_EQ(rig.ledger().used(), 4 * mib);
  CHECK(rig.run(kVram_glTexImage2D, {texture_2d, 1, rgba8, 512, 512, 0, 0, 0, 0}));
  CHECK_EQ(rig.ledger().used(), 5 * mib);
  CHECK(rig.run(kVram_glTexImage2D, {texture_2d, 0, rgba8, 512, 512, 0, 0, 0, 0}));
  CHECK_EQ(rig.ledger().used(), 2 * mib);
  const std::uint32_t gone[] = {5};
  CHECK(rig.run(kVram_glDeleteTextures, {1, reinterpret_cast<std::uintptr_t>(gone)}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK_EQ(rig.guard().objects(), 0u); }

TEST(gl_vram_guard, a_texture_that_does_not_fit_is_out_of_memory_and_leaves_the_books_alone)
{ Rig rig;
  bind(texture_2d_binding, 5);
  CHECK(!rig.run(kVram_glTexImage2D, {texture_2d, 0, rgba8, 20000, 20000, 0, 0, 0, 0}));
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK_EQ(rig.guard().objects(), 0u); }

TEST(gl_vram_guard, immutable_storage_counts_the_whole_mip_chain_once)
{ Rig rig;
  bind(texture_2d_binding, 6);
  CHECK(rig.run(kVram_glTexStorage2D, {texture_2d, 11, rgba8, 1024, 1024}));
  const std::uint64_t chain = rig.ledger().used();
  CHECK(chain > 4 * mib && chain < 6 * mib);
  texture_target_of[9] = texture_2d;
  CHECK(rig.run(kVram_glTextureStorage2D, {9, 1, rgba8, 1024, 1024}));
  CHECK_EQ(rig.ledger().used(), chain + 4 * mib); }

TEST(gl_vram_guard, a_multisampled_texture_costs_its_samples)
{ Rig rig;
  texture_target_of[3] = 0x9100u;
  CHECK(rig.run(kVram_glTextureStorage2DMultisample, {3, 4, rgba8, 512, 512, 1}));
  CHECK_EQ(rig.ledger().used(), 4 * mib);
  bind(0x9104u, 7);
  CHECK(rig.run(kVram_glTexStorage2DMultisample, {0x9100u, 2, rgba8, 512, 512, 1}));
  CHECK_EQ(rig.ledger().used(), 6 * mib); }

TEST(gl_vram_guard, a_named_cube_map_or_array_costs_every_face_and_layer_the_driver_holds_for_its_name)
{ Rig rig;
  constexpr std::uint32_t cube_map = 0x8513u, array_2d = 0x8C1Au, cube_map_array = 0x9009u, volume = 0x806Fu;
  texture_target_of[3] = cube_map;
  CHECK(rig.run(kVram_glTextureStorage2D, {3, 1, rgba8, 512, 512}));
  CHECK_EQ(rig.ledger().used(), 6 * mib);
  texture_target_of[4] = array_2d;
  CHECK(rig.run(kVram_glTextureStorage3D, {4, 2, rgba8, 512, 512, 4}));
  CHECK_EQ(rig.ledger().used(), 6 * mib + 4 * mib + mib);
  texture_target_of[5] = volume;
  CHECK(rig.run(kVram_glTextureStorage3D, {5, 2, rgba8, 256, 256, 16}));
  CHECK_EQ(rig.ledger().used(), 11 * mib + 4 * mib + mib / 2);
  texture_target_of[6] = cube_map_array;
  CHECK(rig.run(kVram_glTextureStorage3D, {6, 1, rgba8, 512, 512, 12}));
  CHECK_EQ(rig.ledger().used(), 15 * mib + mib / 2 + 12 * mib);
  CHECK_EQ(rig.word().count(2u), 0u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_cube_map_past_the_cap_is_out_of_memory_where_one_face_alone_would_fit)
{ Rig rig;
  texture_target_of[3] = 0x8513u;
  CHECK(!rig.run(kVram_glTextureStorage2D, {3, 1, 0x8814u, 8192, 8192}));
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  CHECK_EQ(rig.ledger().used(), 0u);
  texture_target_of[4] = texture_2d;
  CHECK(rig.run(kVram_glTextureStorage2D, {4, 1, 0x8814u, 8192, 8192}));
  CHECK_EQ(rig.ledger().used(), 1024 * mib); }

TEST(gl_vram_guard, a_named_texture_the_driver_knows_no_target_for_is_the_drivers_to_refuse_and_costs_nothing)
{ Rig rig;
  CHECK(rig.run(kVram_glTextureStorage2D, {9, 1, rgba8, 1024, 1024}));
  CHECK(rig.run(kVram_glTextureStorage3D, {0, 1, rgba8, 16, 16, 16}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK_EQ(rig.guard().objects(), 0u);
  CHECK_EQ(rig.word().count(2u), 0u); }

TEST(gl_vram_guard, a_compressed_image_costs_the_size_the_guest_gave)
{ Rig rig;
  bind(texture_2d_binding, 6);
  CHECK(rig.run(kVram_glCompressedTexImage2D, {texture_2d, 0, 0x83F1u, 256, 256, 0, 32768, 0}));
  CHECK_EQ(rig.ledger().used(), 32768u);
  CHECK(rig.run(kVram_glCompressedTexImage2D, {texture_2d, 0, 0x83F1u, 256, 256, 0, 0, 0}));
  CHECK_EQ(rig.ledger().used(), 32768u); }

TEST(gl_vram_guard, a_compressed_cube_face_is_charged_to_the_cube_map_in_a_row_of_its_own)
{ Rig rig;
  constexpr std::uint32_t dxt5 = 0x83F3u;
  bind(cube_map_binding, 7);
  for (std::uint32_t face = 0u; face < 6u; face++)
      CHECK(rig.run(kVram_glCompressedTexImage2D, {positive_x + face, 0, dxt5, 4096, 4096, 0, 16 * mib, 0}));
  CHECK_EQ(rig.ledger().used(), 96 * mib);
  bind(texture_2d_binding, 5);
  CHECK(rig.run(kVram_glTexImage2D, {texture_2d, 0, rgba8, 8192, 8192, 0, 0, 0, 0}));
  CHECK_EQ(rig.ledger().used(), 96 * mib + 256 * mib);
  CHECK(rig.run(kVram_glCompressedTexImage2D, {positive_x + 2u, 0, dxt5, 4, 4, 0, 16, 0}));
  CHECK_EQ(rig.ledger().used(), 80 * mib + 16u + 256 * mib);
  for (std::uint32_t face = 0u; face < 6u; face++)
      CHECK(rig.run(kVram_glCompressedTextureImage2DEXT, {9, positive_x + face, 1, dxt5, 2048, 2048, 0, 4 * mib, 0}));
  CHECK_EQ(rig.ledger().used(), 80 * mib + 16u + 256 * mib + 24 * mib);
  CHECK(rig.run(kVram_glCompressedTexImage2D, {positive_x, 32, dxt5, 4, 4, 0, 16, 0}));
  CHECK_EQ(rig.ledger().used(), 80 * mib + 16u + 256 * mib + 24 * mib);
  const std::uint32_t names[] = {7u, 9u};
  CHECK(rig.run(kVram_glDeleteTextures, {2u, reinterpret_cast<std::uintptr_t>(names)}));
  CHECK_EQ(rig.ledger().used(), 256 * mib);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_generated_mipmap_chain_is_charged_each_level_below_the_base_the_driver_reports)
{ Rig rig;
  constexpr std::uint32_t invalid_operation = 0x0502u;
  constexpr std::uint64_t chain_below_1024 = 4u * ((1u << 20u) - 1u) / 3u;
  bind(texture_2d_binding, 5);
  described[5] = Described{false, 0, 1000, 1024, 1024, 1, static_cast<std::int32_t>(rgba8)};
  CHECK(rig.run(kVram_glTexImage2D, {texture_2d, 0, rgba8, 1024, 1024, 0, 0, 0, 0}));
  CHECK_EQ(rig.ledger().used(), 4 * mib);
  CHECK(rig.run(kVram_glGenerateMipmap, {texture_2d}));
  CHECK_EQ(rig.ledger().used(), 4 * mib + chain_below_1024);
  CHECK(rig.run(kVram_glGenerateMipmap, {texture_2d}));
  CHECK(rig.run(kVram_glTexImage2D, {texture_2d, 1, rgba8, 512, 512, 0, 0, 0, 0}));
  CHECK_EQ(rig.ledger().used(), 4 * mib + chain_below_1024);
  bind(texture_2d_binding, 6);
  described[6] = Described{false, 0, 1000, 4096, 4096, 1, static_cast<std::int32_t>(rgba8)};
  CHECK(rig.judged(kVram_glGenerateMipmap, {texture_2d}, invalid_operation));
  CHECK_EQ(rig.ledger().used(), 4 * mib + chain_below_1024);
  bind(texture_2d_binding, 7);
  described[7] = Described{false, 2, 4, 256, 256, 1, static_cast<std::int32_t>(rgba8)};
  CHECK(rig.run(kVram_glGenerateMipmap, {texture_2d}));
  CHECK_EQ(rig.ledger().used(), 4 * mib + chain_below_1024 + 128u * 128u * 4u + 64u * 64u * 4u);
  bind(texture_2d_binding, 8);
  described[8] = Described{true, 0, 1000, 4096, 4096, 1, static_cast<std::int32_t>(rgba8)};
  CHECK(rig.run(kVram_glGenerateMipmap, {texture_2d}));
  bind(texture_2d_binding, 9);
  described[9] = Described{false, 0, 0, 4096, 4096, 1, static_cast<std::int32_t>(rgba8)};
  CHECK(rig.run(kVram_glGenerateMipmap, {texture_2d}));
  bind(texture_2d_binding, 10);
  CHECK(rig.run(kVram_glGenerateMipmap, {texture_2d}));
  CHECK_EQ(rig.ledger().used(), 4 * mib + chain_below_1024 + 128u * 128u * 4u + 64u * 64u * 4u);
  const std::uint32_t names[] = {5u, 7u};
  CHECK(rig.run(kVram_glDeleteTextures, {2u, reinterpret_cast<std::uintptr_t>(names)}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_mipmap_chain_generated_by_name_or_on_a_unit_is_charged_every_face_and_layer)
{ Rig rig;
  texture_target_of[9] = texture_cube_map;
  described[9] = Described{false, 0, 1000, 64, 64, 1, static_cast<std::int32_t>(rgba8)};
  CHECK(rig.run(kVram_glGenerateTextureMipmap, {9}));
  constexpr std::uint64_t face_below_64 = 4u * (1024u + 256u + 64u + 16u + 4u + 1u);
  CHECK_EQ(rig.ledger().used(), 6u * face_below_64);
  constexpr std::uint32_t texture_2d_array = 0x8C1Au;
  texture_target_of[10] = texture_2d_array;
  described[10] = Described{false, 0, 1000, 16, 16, 8, static_cast<std::int32_t>(rgba8)};
  CHECK(rig.run(kVram_glGenerateTextureMipmapEXT, {10, texture_2d_array}));
  constexpr std::uint64_t layers_below_16 = 8u * 4u * (64u + 16u + 4u + 1u);
  CHECK_EQ(rig.ledger().used(), 6u * face_below_64 + layers_below_16);
  texture_target_of[11] = texture_2d;
  unit_texture[3] = 11;
  described[11] = Described{false, 0, 1000, 4, 4, 1, 0x1234};
  CHECK(rig.run(kVram_glGenerateMultiTexMipmapEXT, {texture0 + 3u, texture_2d}));
  constexpr std::uint64_t unsized_below_4 = 4u * (4u + 1u);
  CHECK_EQ(rig.ledger().used(), 6u * face_below_64 + layers_below_16 + unsized_below_4);
  bind(cube_map_binding, 12);
  described[12] = Described{false, 0, 1000, 4, 4, 1, static_cast<std::int32_t>(rgba8)};
  CHECK(rig.run(kVram_glGenerateMipmap, {texture_cube_map}));
  CHECK_EQ(rig.ledger().used(), 6u * face_below_64 + layers_below_16 + unsized_below_4 + 6u * unsized_below_4);
  CHECK(rig.run(kVram_glCompressedTexImage2D, {positive_x + 5u, 1, 0x83F3u, 2, 2, 0, 16, 0}));
  CHECK_EQ(rig.ledger().used(), 6u * face_below_64 + layers_below_16 + unsized_below_4 + 6u * unsized_below_4);
  const std::uint32_t names[] = {9u, 10u, 11u, 12u};
  CHECK(rig.run(kVram_glDeleteTextures, {4u, reinterpret_cast<std::uintptr_t>(names)}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_sparse_texture_costs_nothing_until_pages_are_committed_and_gives_them_back_on_decommit)
{ Rig rig;
  bind(texture_2d_binding, 5);
  sparse_texture = 5u;
  CHECK(rig.run(kVram_glTexStorage2D, {texture_2d, 1u, rgba8, 16384u, 16384u}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK(rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 128u, 64u, 1u, 1u}));
  CHECK_EQ(rig.ledger().used(), 128u * 64u * 4u);
  CHECK(rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 128u, 0u, 0u, 128u, 64u, 1u, 1u}));
  CHECK_EQ(rig.ledger().used(), 2u * 128u * 64u * 4u);
  CHECK(rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 128u, 64u, 1u, 0u}));
  CHECK_EQ(rig.ledger().used(), 128u * 64u * 4u);
  CHECK(rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 4096u, 4096u, 1u, 0u}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_commitment_past_the_cap_is_out_of_memory_and_deleting_the_texture_returns_what_was_committed)
{ Rig rig;
  bind(texture_2d_binding, 6);
  sparse_texture = 6u;
  CHECK(rig.run(kVram_glTexStorage2D, {texture_2d, 1u, rgba8, 16384u, 16384u}));
  CHECK(rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 4096u, 4096u, 1u, 1u}));
  CHECK_EQ(rig.ledger().used(), 64 * mib);
  CHECK(!rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 32768u, 32768u, 1u, 1u}));
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  CHECK_EQ(rig.ledger().used(), 64 * mib);
  const std::uint32_t names[] = {6u};
  CHECK(rig.run(kVram_glDeleteTextures, {1u, reinterpret_cast<std::uintptr_t>(names)}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_texture_that_is_not_sparse_ignores_commitment_and_keeps_charging_its_storage)
{ Rig rig;
  bind(texture_2d_binding, 7);
  CHECK(rig.run(kVram_glTexStorage2D, {texture_2d, 1u, rgba8, 64u, 64u}));
  CHECK_EQ(rig.ledger().used(), 64u * 64u * 4u);
  CHECK(rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 64u, 64u, 1u, 1u}));
  CHECK_EQ(rig.ledger().used(), 64u * 64u * 4u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_texture_is_sparse_only_when_the_driver_says_so_as_its_storage_is_made)
{ Rig rig;
  texture_target_of[3] = texture_2d;
  sparse_texture = 3u;
  CHECK(rig.run(kVram_glTextureStorage2D, {3, 1, rgba8, 16384, 16384}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK(rig.run(kVram_glTexturePageCommitmentEXT, {3, 0, 0, 0, 0, 256, 256, 1, 1}));
  CHECK_EQ(rig.ledger().used(), 256u * 256u * 4u);
  texture_target_of[4] = texture_2d;
  CHECK(rig.run(kVram_glTextureStorage2D, {4, 1, rgba8, 4096, 4096}));
  CHECK_EQ(rig.ledger().used(), 64 * mib + 256u * 256u * 4u);
  CHECK(rig.run(kVram_glTexturePageCommitmentEXT, {4, 0, 0, 0, 0, 256, 256, 1, 1}));
  CHECK_EQ(rig.ledger().used(), 64 * mib + 256u * 256u * 4u);
  rig.gl().glGetTextureParameteriv = nullptr;
  texture_target_of[5] = texture_2d;
  sparse_texture = 5u;
  CHECK(rig.run(kVram_glTextureStorage2DEXT, {5, texture_2d, 1, rgba8, 1024, 1024}));
  CHECK_EQ(rig.ledger().used(), 68 * mib + 256u * 256u * 4u);
  CHECK_EQ(pending_error, 0u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_host_without_sparse_textures_is_never_asked_whether_a_texture_is_sparse)
{ Rig rig;
  host_lists_sparse = false;
  texture_target_of[3] = texture_2d;
  sparse_texture = 3u;
  CHECK(rig.run(kVram_glTextureStorage2D, {3, 1, rgba8, 4096, 4096}));
  CHECK_EQ(rig.ledger().used(), 64 * mib);
  texture_target_of[4] = texture_2d;
  CHECK(rig.run(kVram_glTextureStorage2D, {4, 1, rgba8, 4096, 4096}));
  CHECK_EQ(rig.ledger().used(), 128 * mib);
  CHECK_EQ(sparse_asked, 0u);
  CHECK_EQ(pending_error, 0u);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_renderbuffer_counts_by_name_or_by_binding_and_is_freed_by_deletion)
{ Rig rig;
  bind(0x8CA7u, 2);
  CHECK(rig.run(kVram_glRenderbufferStorage, {0x8D41u, rgba8, 1024, 1024}));
  CHECK(rig.run(kVram_glNamedRenderbufferStorageMultisample, {4, 4, rgba8, 512, 512}));
  CHECK_EQ(rig.ledger().used(), 8 * mib);
  CHECK(!rig.run(kVram_glNamedRenderbufferStorage, {5, rgba8, 20000, 20000}));
  const std::uint32_t gone[] = {2, 4};
  CHECK(rig.run(kVram_glDeleteRenderbuffers, {2, reinterpret_cast<std::uintptr_t>(gone)}));
  CHECK_EQ(rig.ledger().used(), 0u); }

TEST(gl_vram_guard, arguments_the_driver_would_call_invalid_are_passed_through_uncounted)
{ Rig rig;
  bind(texture_2d_binding, 5);
  CHECK(rig.run(kVram_glTexImage2D, {texture_2d, 0, rgba8, 0, 1024, 0, 0, 0, 0}));
  CHECK(rig.run(kVram_glTexStorage2D, {texture_2d, 0, rgba8, 1024, 1024}));
  CHECK(rig.run(kVram_glTexImage2D, {0x8063u, 0, rgba8, 99999, 99999, 0, 0, 0, 0}));
  CHECK(rig.run(kVram_glNamedRenderbufferStorage, {5, rgba8, static_cast<std::uint64_t>(-4), 100}));
  CHECK(rig.run(kVram_glDeleteTextures, {1, 0}));
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK_EQ(rig.word().count(out_of_memory_kind), 0u); }

TEST(gl_vram_guard, a_context_with_no_ledger_is_never_refused)
{ Rig rig;
  rig.guard().bind(nullptr, nullptr);
  rig.bind_buffer(array_buffer, 3);
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 100000 * mib}));
  CHECK_EQ(rig.guard().objects(), 0u); }

TEST(gl_vram_guard, an_object_that_cannot_be_recorded_is_refused_and_returns_its_bytes)
{ Rig rig;
  rig.bind_buffer(array_buffer, 3);
  rig.blocks().fail_from(rig.blocks().requests() + 1u);
  bool refused = false;
  for (std::uint32_t name = 1u; name < 200u && !refused; name++) {
      rig.bind_buffer(array_buffer, static_cast<std::int32_t>(name));
      refused = !rig.run(kVram_glBufferData, {array_buffer, mib});
  }
  CHECK(refused);
  CHECK(rig.guard().invariants_hold());
  CHECK_EQ(rig.ledger().used(), rig.guard().held()); }

TEST(gl_vram_guard, a_context_that_shares_with_no_one_returns_everything_it_left_behind_when_it_parts)
{ Rig rig;
  for (std::uint32_t name = 1u; name <= 6u; name++) CHECK(rig.run(kVram_glNamedBufferData, {name, 50 * mib}));
  CHECK_EQ(rig.ledger().used(), 300 * mib);
  rig.guard().part();
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK_EQ(rig.guard().objects(), 0u);
  CHECK(rig.guard().invariants_hold()); }

namespace {

struct GroupRig {
    GroupRig() : blocks(), books(blocks), group_books(books), first(), second()
    { second.guard().bind(&first.ledger(), nullptr);
      first.guard().join(group_books);
      second.guard().join(group_books); }

    av::FailingBlocks blocks;
    av::GlVramBooks   books;
    av::GlGroupBooks  group_books;
    Rig               first;
    Rig               second;
};

}

TEST(gl_vram_guard_share_group, a_context_that_shuts_down_refunds_nothing_its_siblings_keep_alive)
{ GroupRig group;
  CHECK_EQ(group.books.members(), 2u);
  CHECK(group.first.run(kVram_glNamedBufferData, {1, 100 * mib}));
  group.first.guard().part();
  CHECK_EQ(group.first.ledger().used(), 100 * mib);
  CHECK_EQ(group.books.members(), 1u);
  CHECK(group.first.guard().invariants_hold());
  constexpr std::uint32_t rounds = 64u;
  std::uint32_t kept = 0u;
  bool refused = false;
  for (std::uint32_t round = 0u; round < rounds && !refused; round++) {
      group.first.guard().bind(&group.first.ledger(), nullptr);
      group.first.guard().join(group.group_books);
      refused = !group.first.run(kVram_glNamedBufferData, {10u + round, 100 * mib});
      if (!refused) kept++;
      group.first.guard().part();
  }
  CHECK(refused);
  CHECK(kept >= 4u && kept < rounds);
  CHECK_EQ(group.first.ledger().used(), (1u + kept) * 100 * mib);
  CHECK_EQ(group.second.guard().held(), group.first.ledger().used());
  CHECK(group.second.guard().invariants_hold());
  group.second.guard().part();
  CHECK_EQ(group.first.ledger().used(), 0u);
  CHECK_EQ(group.books.members(), 0u);
  CHECK_EQ(group.books.objects(), 0u); }

TEST(gl_vram_guard_share_group, an_object_made_in_one_context_is_respecified_and_refunded_by_another)
{ GroupRig group;
  CHECK(group.first.run(kVram_glNamedBufferData, {3, 100 * mib}));
  texture_target_of[4] = texture_2d;
  CHECK(group.first.run(kVram_glTextureStorage2D, {4, 1, rgba8, 1024, 1024}));
  CHECK(group.second.run(kVram_glNamedBufferData, {3, 50 * mib}));
  CHECK_EQ(group.first.ledger().used(), 54 * mib);
  const std::uint32_t buffers[] = {3}, textures[] = {4};
  CHECK(group.second.run(kVram_glDeleteBuffers, {1, reinterpret_cast<std::uintptr_t>(buffers)}));
  CHECK(group.second.run(kVram_glDeleteTextures, {1, reinterpret_cast<std::uintptr_t>(textures)}));
  CHECK_EQ(group.first.ledger().used(), 0u);
  CHECK_EQ(group.first.guard().objects(), 0u);
  CHECK(group.first.guard().invariants_hold()); }

TEST(gl_vram_guard_share_group, a_group_one_of_whose_contexts_leaked_stays_charged_after_the_last_leaves)
{ GroupRig group;
  CHECK(group.first.run(kVram_glNamedBufferData, {3, 100 * mib}));
  CHECK(group.second.run(kVram_glNamedBufferData, {4, 100 * mib}));
  group.first.guard().abandon();
  CHECK_EQ(group.first.ledger().used(), 200 * mib);
  group.second.guard().part();
  CHECK_EQ(group.first.ledger().used(), 200 * mib);
  CHECK_EQ(group.books.members(), 0u);
  CHECK_EQ(group.books.objects(), 0u);
  CHECK_EQ(group.books.held(), 0u);
  CHECK(group.books.invariants_hold());
  group.second.guard().join(group.group_books);
  CHECK(group.second.run(kVram_glNamedBufferData, {3, mib}));
  CHECK_EQ(group.first.ledger().used(), 201 * mib);
  group.second.guard().part();
  CHECK_EQ(group.first.ledger().used(), 200 * mib); }

TEST(gl_vram_guard_share_group, a_context_on_another_gpu_keeps_its_own_books)
{ GroupRig group;
  Rig elsewhere;
  elsewhere.guard().join(group.group_books);
  CHECK_EQ(group.books.members(), 2u);
  CHECK(elsewhere.run(kVram_glNamedBufferData, {3, 100 * mib}));
  CHECK_EQ(elsewhere.ledger().used(), 100 * mib);
  CHECK_EQ(group.first.ledger().used(), 0u);
  elsewhere.guard().join(group.group_books);
  CHECK_EQ(group.books.members(), 2u);
  CHECK(elsewhere.guard().invariants_hold());
  CHECK_EQ(group.group_books.books(), 2u);
  elsewhere.guard().part();
  CHECK_EQ(elsewhere.ledger().used(), 0u);
  CHECK_EQ(group.books.members(), 2u);
  CHECK_EQ(group.group_books.books(), 1u); }

TEST(gl_vram_guard_share_group, an_object_is_refunded_to_the_books_it_was_charged_to_whichever_context_deletes_it)
{ GroupRig group;
  Rig elsewhere;
  elsewhere.guard().join(group.group_books);
  CHECK(elsewhere.run(kVram_glNamedBufferData, {3, 100 * mib}));
  texture_target_of[4] = texture_2d;
  CHECK(elsewhere.run(kVram_glTextureStorage2D, {4, 1, rgba8, 1024, 1024}));
  CHECK(elsewhere.run(kVram_glNamedRenderbufferStorage, {5, rgba8, 1024, 1024}));
  CHECK(group.first.run(kVram_glNamedBufferData, {6, 50 * mib}));
  CHECK_EQ(elsewhere.ledger().used(), 108 * mib);
  CHECK_EQ(group.first.ledger().used(), 50 * mib);
  const std::uint32_t buffers[] = {3}, textures[] = {4}, renderbuffers[] = {5}, sibling_s[] = {6};
  CHECK(group.first.run(kVram_glDeleteBuffers, {1, reinterpret_cast<std::uintptr_t>(buffers)}));
  CHECK_EQ(elsewhere.ledger().used(), 8 * mib);
  CHECK(group.second.run(kVram_glDeleteTextures, {1, reinterpret_cast<std::uintptr_t>(textures)}));
  CHECK(group.first.run(kVram_glDeleteRenderbuffers, {1, reinterpret_cast<std::uintptr_t>(renderbuffers)}));
  CHECK_EQ(elsewhere.ledger().used(), 0u);
  CHECK_EQ(elsewhere.guard().objects(), 0u);
  CHECK(elsewhere.run(kVram_glDeleteBuffers, {1, reinterpret_cast<std::uintptr_t>(sibling_s)}));
  CHECK_EQ(group.first.ledger().used(), 0u);
  CHECK_EQ(group.books.objects(), 0u);
  CHECK(elsewhere.guard().invariants_hold());
  CHECK(group.first.guard().invariants_hold());
  elsewhere.guard().part(); }


namespace {

constexpr std::uint32_t pixel_pack_buffer = 0x88EBu;
constexpr std::uint32_t stream_draw = 0x88E0u, static_read = 0x88E5u;
constexpr std::uint64_t map_write_bit = 0x2u, persistent_bit = 0x40u, dynamic_storage_bit = 0x100u;

struct HostRig {
    HostRig() : rig(), host()
    { host.budget(300 * mib);
      rig.guard().bind(&rig.ledger(), &host); }

    Rig               rig;
    av::HostRamLedger host;
};

}

TEST(gl_vram_guard_host_ram, a_buffer_the_driver_keeps_for_reading_back_also_counts_against_the_vms_host_ram)
{ HostRig fixture;
  fixture.rig.bind_buffer(array_buffer, 3);
  CHECK(fixture.rig.run(kVram_glBufferData, {array_buffer, 100 * mib, 0, static_read}));
  CHECK_EQ(fixture.host.used(), 100 * mib);
  CHECK_EQ(fixture.rig.ledger().used(), 100 * mib);
  CHECK_EQ(fixture.rig.guard().host_held(), 100 * mib);
  fixture.rig.bind_buffer(array_buffer, 4);
  CHECK(!fixture.rig.run(kVram_glBufferData, {array_buffer, 250 * mib, 0, static_read}));
  CHECK_EQ(fixture.rig.word().count(out_of_memory_kind), 1u);
  CHECK_EQ(fixture.host.used(), 100 * mib);
  CHECK_EQ(fixture.rig.ledger().used(), 100 * mib);
  CHECK(fixture.rig.guard().invariants_hold()); }

TEST(gl_vram_guard_host_ram, a_buffer_for_drawing_is_the_cards_and_never_touches_host_ram)
{ HostRig fixture;
  fixture.rig.bind_buffer(array_buffer, 3);
  CHECK(fixture.rig.run(kVram_glBufferData, {array_buffer, 100 * mib, 0, stream_draw}));
  CHECK_EQ(fixture.host.used(), 0u);
  CHECK_EQ(fixture.rig.ledger().used(), 100 * mib); }

TEST(gl_vram_guard_host_ram, pixel_transfer_buffers_and_mappable_storage_count_as_host_ram)
{ HostRig fixture;
  fixture.rig.bind_buffer(pixel_pack_buffer, 5);
  CHECK(fixture.rig.run(kVram_glBufferData, {pixel_pack_buffer, 40 * mib, 0, stream_draw}));
  CHECK_EQ(fixture.host.used(), 40 * mib);
  CHECK(fixture.rig.run(kVram_glNamedBufferStorage, {9, 60 * mib, 0, map_write_bit | persistent_bit}));
  CHECK_EQ(fixture.host.used(), 100 * mib);
  CHECK(fixture.rig.run(kVram_glNamedBufferStorage, {10, 60 * mib, 0, dynamic_storage_bit}));
  CHECK_EQ(fixture.host.used(), 100 * mib);
  CHECK(!fixture.rig.run(kVram_glNamedBufferStorage, {11, 250 * mib, 0, map_write_bit}));
  CHECK_EQ(fixture.rig.ledger().used(), 160 * mib); }

TEST(gl_vram_guard_host_ram, respecifying_a_buffer_follows_its_new_residency_in_both_directions)
{ HostRig fixture;
  fixture.rig.bind_buffer(array_buffer, 3);
  CHECK(fixture.rig.run(kVram_glBufferData, {array_buffer, 100 * mib, 0, static_read}));
  CHECK(fixture.rig.run(kVram_glBufferData, {array_buffer, 50 * mib, 0, static_read}));
  CHECK_EQ(fixture.host.used(), 50 * mib);
  CHECK(fixture.rig.run(kVram_glBufferData, {array_buffer, 50 * mib, 0, stream_draw}));
  CHECK_EQ(fixture.host.used(), 0u);
  CHECK_EQ(fixture.rig.ledger().used(), 50 * mib);
  CHECK(fixture.rig.guard().invariants_hold()); }

TEST(gl_vram_guard_host_ram, deleting_the_buffer_gives_its_host_ram_back_and_clearing_returns_the_rest)
{ HostRig fixture;
  CHECK(fixture.rig.run(kVram_glNamedBufferData, {7, 100 * mib, 0, static_read}));
  CHECK(fixture.rig.run(kVram_glNamedBufferData, {8, 100 * mib, 0, static_read}));
  const std::uint32_t gone[] = {7};
  CHECK(fixture.rig.run(kVram_glDeleteBuffers, {1, reinterpret_cast<std::uintptr_t>(gone)}));
  CHECK_EQ(fixture.host.used(), 100 * mib);
  fixture.rig.guard().part();
  CHECK_EQ(fixture.host.used(), 0u);
  CHECK_EQ(fixture.rig.ledger().used(), 0u); }

TEST(gl_vram_guard_host_ram, a_card_refusal_after_the_host_side_took_its_share_gives_that_share_back)
{ HostRig fixture;
  fixture.rig.bind_buffer(array_buffer, 3);
  CHECK(fixture.rig.run(kVram_glBufferData, {array_buffer, 100 * mib, 0, static_read}));
  fixture.rig.bind_buffer(array_buffer, 4);
  CHECK(fixture.rig.run(kVram_glBufferData, {array_buffer, 800 * mib, 0, stream_draw}));
  fixture.rig.bind_buffer(array_buffer, 5);
  CHECK(!fixture.rig.run(kVram_glBufferData, {array_buffer, 200 * mib, 0, static_read}));
  CHECK_EQ(fixture.host.used(), 100 * mib);
  CHECK_EQ(fixture.rig.guard().host_held(), 100 * mib);
  CHECK(fixture.rig.guard().invariants_hold()); }

TEST(gl_vram_guard_host_ram, a_failed_record_of_the_card_side_leaves_the_host_side_as_it_was)
{ HostRig fixture;
  fixture.rig.bind_buffer(array_buffer, 3);
  CHECK(fixture.rig.run(kVram_glBufferData, {array_buffer, 100 * mib, 0, static_read}));
  CHECK(!fixture.rig.run(kVram_glBufferData, {array_buffer, 2000 * mib, 0, static_read}));
  CHECK_EQ(fixture.host.used(), 100 * mib);
  CHECK_EQ(fixture.rig.guard().host_held(), 100 * mib);
  CHECK(fixture.rig.guard().invariants_hold()); }

TEST(gl_vram_guard_host_ram, a_readback_buffer_the_host_cannot_spare_is_out_of_memory_and_a_drawing_buffer_is_not)
{ HostRig fixture;
  av::FakeMemoryGauge gauge;
  gauge.free_bytes = 100 * mib;
  fixture.host.watch(&gauge);
  fixture.host.floor(90 * mib);
  fixture.rig.bind_buffer(array_buffer, 3);
  CHECK(!fixture.rig.run(kVram_glBufferData, {array_buffer, 50 * mib, 0, static_read}));
  CHECK_EQ(fixture.rig.word().count(out_of_memory_kind), 1u);
  CHECK_EQ(fixture.host.used(), 0u);
  fixture.rig.bind_buffer(array_buffer, 4);
  CHECK(fixture.rig.run(kVram_glBufferData, {array_buffer, 50 * mib, 0, stream_draw}));
  CHECK_EQ(fixture.host.used(), 0u);
  CHECK(fixture.rig.guard().invariants_hold()); }

namespace {

constexpr std::uint32_t invalid_operation = 0x0502u, invalid_operation_kind = 2u;

struct Recorded {
    bool                       found = false;
    bool                       refused = false;
    av::GlBufferStores::Store  store{av::GlBufferStores::Kind::data, 9u, 9u};
};

Recorded recorded(Rig &rig, std::uint32_t buffer)
{ Recorded told;
  told.found = rig.stores().answer(buffer, told.store, told.refused);
  return told; }

}

TEST(gl_vram_guard, a_buffer_store_the_driver_takes_is_recorded_as_the_application_made_it)
{ Rig rig;
  CHECK(rig.run(kVram_glNamedBufferStorage, {10, 4096, 0, 0x42}));
  Recorded told = recorded(rig, 10u);
  CHECK(told.found);
  CHECK(told.store.kind_ == av::GlBufferStores::Kind::storage);
  CHECK_EQ(told.store.flags_, 0x42u);
  CHECK_EQ(told.store.size_, 4096u);
  CHECK(!told.refused);
  rig.bind_buffer(array_buffer, 11);
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 512, 0, stream_draw}));
  told = recorded(rig, 11u);
  CHECK(told.store.kind_ == av::GlBufferStores::Kind::data);
  CHECK_EQ(told.store.flags_, 0x0103u);
  CHECK_EQ(told.store.size_, 512u);
  CHECK(rig.run(kVram_glBufferStorage, {array_buffer, 256, 0, 0x2}));
  told = recorded(rig, 11u);
  CHECK(told.store.kind_ == av::GlBufferStores::Kind::storage);
  CHECK_EQ(told.store.flags_, 0x2u);
  CHECK(rig.run(kVram_glNamedBufferDataEXT, {12, 64, 0, stream_draw}));
  CHECK(recorded(rig, 12u).store.kind_ == av::GlBufferStores::Kind::data);
  CHECK(rig.run(kVram_glNamedBufferStorageEXT, {13, 64, 0, 0x1}));
  CHECK_EQ(recorded(rig, 13u).store.flags_, 0x1u);
  CHECK(rig.stores().invariants_hold());
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_store_the_driver_refuses_keeps_the_store_before_it_and_is_recorded_refused)
{ Rig rig;
  CHECK(rig.run(kVram_glNamedBufferData, {10, 4096, 0, stream_draw}));
  CHECK(rig.judged(kVram_glNamedBufferStorage, {10, 1024, 0, 0x42}, invalid_operation));
  CHECK_EQ(rig.word().count(invalid_operation_kind), 1u);
  Recorded told = recorded(rig, 10u);
  CHECK(told.refused);
  CHECK(told.store.kind_ == av::GlBufferStores::Kind::data);
  CHECK_EQ(told.store.size_, 4096u);
  CHECK(rig.run(kVram_glNamedBufferData, {10, 64, 0, stream_draw}));
  told = recorded(rig, 10u);
  CHECK(!told.refused);
  CHECK_EQ(told.store.size_, 64u);
  CHECK(rig.judged(kVram_glNamedBufferData, {14, ~0ull, 0, stream_draw}, 0x0501u));
  told = recorded(rig, 14u);
  CHECK(!told.found);
  CHECK(told.refused);
  CHECK(rig.stores().invariants_hold()); }

TEST(gl_vram_guard, stores_are_recorded_in_a_context_with_no_ledger)
{ Rig rig;
  rig.guard().bind(nullptr, nullptr);
  CHECK(rig.run(kVram_glNamedBufferStorage, {10, 4096, 0, 0x42}));
  CHECK_EQ(recorded(rig, 10u).store.flags_, 0x42u);
  CHECK(rig.judged(kVram_glNamedBufferStorage, {10, 4096, 0, 0x40}, invalid_operation));
  CHECK(recorded(rig, 10u).refused);
  CHECK_EQ(rig.word().count(invalid_operation_kind), 1u);
  CHECK(rig.guard().admit(kVramCommands, nullptr));
  CHECK(!rig.stores().pending());
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_store_there_is_no_room_to_record_is_refused_as_out_of_memory_before_the_driver)
{ Rig rig;
  rig.store_blocks().fail_from(rig.store_blocks().requests() + 1u);
  CHECK(!rig.run(kVram_glNamedBufferStorage, {10, 4096, 0, 0x42}));
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  CHECK_EQ(rig.ledger().used(), 0u);
  CHECK(!rig.stores().pending());
  rig.store_blocks().heal();
  CHECK(rig.run(kVram_glNamedBufferStorage, {10, 4096, 0, 0x42}));
  CHECK(recorded(rig, 10u).found);
  CHECK(rig.guard().invariants_hold()); }

TEST(gl_vram_guard, a_store_the_books_refuse_records_nothing)
{ Rig rig;
  CHECK(!rig.run(kVram_glNamedBufferStorage, {10, 4096 * mib, 0, 0x42}));
  CHECK_EQ(rig.word().count(out_of_memory_kind), 1u);
  const Recorded told = recorded(rig, 10u);
  CHECK(!told.found);
  CHECK(!told.refused);
  CHECK(!rig.stores().pending());
  CHECK(rig.run(kVram_glBufferData, {array_buffer, 64, 0, stream_draw}));
  CHECK(!recorded(rig, 0u).found);
  CHECK(!rig.run(kVram_glBufferData, {0x1234u, 64, 0, stream_draw}));
  CHECK_EQ(rig.word().count(invalid_enum_kind), 1u);
  CHECK(!rig.stores().pending()); }

namespace {

constexpr std::uint32_t store_kinds = 5u;

// A store of each kind, made as the backend makes it: glBufferData and glBufferStorage through the guard, which
// charges them (both kept for reading back, so the host's ledger is charged too), and a memory object's, a pin's and a
// slice's through the store book alone, whose pages are no card memory of the call's.
bool make_store(Rig &rig, std::uint32_t kind, std::uint32_t buffer, std::uint64_t bytes)
{ using Kind = av::GlBufferStores::Kind;
  if (kind == 0u) return rig.run(kVram_glNamedBufferData, {buffer, bytes, 0u, static_read});
  if (kind == 1u) return rig.run(kVram_glNamedBufferStorage, {buffer, bytes, 0u, map_write_bit});
  const Kind uncharged[] = {Kind::memory, Kind::pinned, Kind::slice};
  if (rig.stores().open(buffer, av::GlBufferStores::Store{uncharged[kind - 2u], 0u, bytes}) != av::Status::ok)
      return false;
  rig.stores().settle(0u);
  return true; }

}

TEST(gl_vram_guard_host_ram, a_store_that_replaces_another_leaves_the_books_holding_its_own_charge_whatever_the_two_kinds)
{ for (std::uint32_t replaced = 0u; replaced < store_kinds; replaced++)
      for (std::uint32_t made = 0u; made < store_kinds; made++) {
          HostRig fixture;
          const std::uint64_t charged = made < 2u ? 100 * mib : 0u;
          CHECK(make_store(fixture.rig, replaced, 3u, 200 * mib));
          CHECK(make_store(fixture.rig, made, 3u, 100 * mib));
          CHECK_EQ(fixture.rig.ledger().used(), charged);
          CHECK_EQ(fixture.host.used(), charged);
          CHECK_EQ(fixture.rig.guard().held(), charged);
          CHECK_EQ(fixture.rig.guard().host_held(), charged);
          const std::uint32_t gone[] = {3u};
          CHECK(fixture.rig.run(kVram_glDeleteBuffers, {1u, reinterpret_cast<std::uintptr_t>(gone)}));
          CHECK_EQ(fixture.rig.ledger().used(), 0u);
          CHECK_EQ(fixture.host.used(), 0u);
          CHECK(fixture.rig.guard().invariants_hold());
      } }

TEST(gl_vram_guard_host_ram, a_store_the_driver_refuses_leaves_the_charge_of_the_one_the_buffer_keeps)
{ HostRig fixture;
  CHECK(make_store(fixture.rig, 0u, 3u, 200 * mib));
  CHECK_EQ(fixture.rig.stores().open(3u, av::GlBufferStores::Store{av::GlBufferStores::Kind::pinned, 0u, 1u}),
           av::Status::ok);
  fixture.rig.stores().settle(0x0502u);
  CHECK_EQ(fixture.rig.ledger().used(), 200 * mib);
  CHECK_EQ(fixture.host.used(), 200 * mib);
  CHECK(fixture.rig.guard().invariants_hold()); }

TEST(gl_vram_guard_share_group, a_replaced_store_gives_its_charge_back_to_the_books_the_context_charges_in_or_out_of_its_group)
{ GroupRig group;
  CHECK(group.first.run(kVram_glNamedBufferData, {1, 100 * mib}));
  CHECK_EQ(group.first.ledger().used(), 100 * mib);
  CHECK_EQ(group.first.stores().open(1u, av::GlBufferStores::Store{av::GlBufferStores::Kind::slice, 0u, 1u}),
           av::Status::ok);
  group.first.stores().settle(0u);
  CHECK_EQ(group.first.ledger().used(), 0u);
  CHECK_EQ(group.first.guard().objects(), 0u);
  group.first.guard().part();
  CHECK(group.first.run(kVram_glNamedBufferData, {2, 100 * mib}));
  CHECK_EQ(group.first.ledger().used(), 100 * mib);
  CHECK_EQ(group.first.stores().open(2u, av::GlBufferStores::Store{av::GlBufferStores::Kind::memory, 0u, 1u}),
           av::Status::ok);
  group.first.stores().settle(0u);
  CHECK_EQ(group.first.ledger().used(), 0u);
  CHECK(group.first.guard().invariants_hold()); }

TEST(gl_vram_guard_share_group, what_replaces_a_store_a_level_or_a_commitment_gives_back_the_charge_to_the_books_it_was_made_in)
{ GroupRig group;
  HostRig  away;
  away.rig.guard().join(group.group_books);
  away.rig.bind_buffer(array_buffer, 3);
  CHECK(away.rig.run(kVram_glBufferData, {array_buffer, 100 * mib, 0, static_read}));
  CHECK_EQ(away.host.used(), 100 * mib);
  CHECK(group.first.run(kVram_glNamedBufferData, {3, 50 * mib, 0, stream_draw}));
  CHECK_EQ(group.first.ledger().used(), 50 * mib);
  CHECK_EQ(away.rig.ledger().used(), 0u);
  CHECK_EQ(away.host.used(), 0u);
  CHECK(away.rig.run(kVram_glNamedBufferData, {3, 20 * mib, 0, stream_draw}));
  CHECK_EQ(group.first.ledger().used(), 0u);
  CHECK_EQ(away.rig.ledger().used(), 20 * mib);
  CHECK_EQ(group.first.stores().open(3u, av::GlBufferStores::Store{av::GlBufferStores::Kind::memory, 0u, 1u}),
           av::Status::ok);
  group.first.stores().settle(0u);
  CHECK_EQ(away.rig.ledger().used(), 0u);
  bind(texture_2d_binding, 5);
  CHECK(away.rig.run(kVram_glTexImage2D, {texture_2d, 0, rgba8, 1024, 1024, 0, 0, 0, 0}));
  CHECK_EQ(away.rig.ledger().used(), 4 * mib);
  CHECK(group.second.run(kVram_glTexImage2D, {texture_2d, 0, rgba8, 512, 512, 0, 0, 0, 0}));
  CHECK_EQ(away.rig.ledger().used(), 0u);
  CHECK_EQ(group.first.ledger().used(), mib);
  bind(texture_2d_binding, 6);
  sparse_texture = 6u;
  CHECK(away.rig.run(kVram_glTexStorage2D, {texture_2d, 1u, rgba8, 16384u, 16384u}));
  CHECK(away.rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 128u, 64u, 1u, 1u}));
  CHECK_EQ(away.rig.ledger().used(), 128u * 64u * 4u);
  CHECK(group.first.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 128u, 0u, 0u, 128u, 64u, 1u, 1u}));
  CHECK_EQ(away.rig.ledger().used(), 0u);
  CHECK_EQ(group.first.ledger().used(), mib + 2u * 128u * 64u * 4u);
  CHECK(away.rig.run(kVram_glTexPageCommitmentARB, {texture_2d, 0u, 0u, 0u, 0u, 4096u, 4096u, 1u, 0u}));
  CHECK_EQ(group.first.ledger().used(), mib);
  CHECK_EQ(away.rig.ledger().used(), 0u);
  CHECK_EQ(away.rig.guard().objects(), 0u);
  CHECK(away.rig.guard().invariants_hold());
  CHECK(group.first.guard().invariants_hold());
  away.rig.guard().part(); }
