#include "core/trace/state_writer.hpp"
#include "device/abi/av_executor.h"
#include "guest/probe/gl_probe.hpp"
#include "guest/suite/guest_report.hpp"
#include "harness/guest/directory_image_sink.hpp"
#include "harness/executor/executor_library_file.hpp"
#include "harness/executor/lent_block_answer.hpp"
#include "harness/executor/widest_host_gpu.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/fullstack/full_stack_rig.hpp"
#include "core/log/keyed_log.hpp"
#include "harness/icd/counted_wake_signal.hpp"
#include "harness/icd/fake_opengl32.hpp"
#include "harness/icd/lock_trace.hpp"
#include "harness/icd/opengl32_gl_entry.hpp"
#include "harness/icd/recording_log.hpp"
#include "harness/icd/recording_thread_lock.hpp"
#include "harness/icd/scripted_adapter_order.hpp"
#include "harness/icd/scripted_thread.hpp"
#include "harness/icd/scripted_thread_slot.hpp"
#include "harness/icd/scripted_window_chains.hpp"
#include "harness/icd/scripted_window_surface.hpp"
#include "harness/platform/mock_platform.hpp"
#include "icd/opengl/gl_icd_binding.hpp"
#include "icd/opengl/gl_icd_root.hpp"
#include "icd/common/window_present_queue.hpp"
#include "icd/opengl/back_buffer_presenter.hpp"
#include "icd/opengl/batch_ready.hpp"

#include "gl_protocol_ids.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using av::DdiKmt;
using av::ExecutorLibraryFile;
using av::FakeOpengl32;
using av::FullStackRig;
using av::LockTrace;
using av::MockPlatform;
using av::RecordingLog;
using av::RecordingThreadLock;
using av::ScriptedThreadSlot;
using av::ScriptedWindowSurface;
using av::WidestHostGpu;
using av::glicd::GlIcdRoot;

namespace {

constexpr GLenum gl_renderer = 0x1F01u, gl_version = 0x1F02u;
constexpr GLenum gl_texture_2d = 0x0DE1u, gl_rgba = 0x1908u, gl_unsigned_byte = 0x1401u;
constexpr GLenum gl_framebuffer = 0x8D40u, gl_color_attachment0 = 0x8CE0u, gl_framebuffer_complete = 0x8CD5u;
constexpr GLbitfield gl_color_buffer_bit = 0x4000u;
constexpr std::uint32_t side = 64u;
constexpr std::uint32_t window_side = 32u;
constexpr std::size_t   renderer_bytes = 256u;
constexpr std::size_t   pixel_blob_floor = 4096u;

constexpr std::uint32_t slot_new_list = 0u, slot_end_list = 1u, slot_call_list = 2u, slot_gen_lists = 5u,
                        slot_begin = 7u, slot_color_3f = 13u, slot_end = 43u, slot_vertex_2f = 128u,
                        slot_hint = 158u, slot_load_identity = 290u, slot_matrix_mode = 293u,
                        slot_get_integerv = 263u;
constexpr std::uint32_t slot_tex_image_2d = 183u, slot_clear = 203u, slot_clear_color = 206u,
                        slot_finish = 216u, slot_flush = 217u, slot_read_pixels = 256u, slot_get_error = 261u,
                        slot_get_string = 275u, slot_bind_texture = 307u, slot_gen_textures = 328u;

std::uint32_t held_slices(const char *line)
{
    const char *const end = std::strchr(line, '\n');
    const char *const held = std::strstr(line, " held=");
    if (held == nullptr || (end != nullptr && held > end)) return ~0u;
    return static_cast<std::uint32_t>(std::strtoul(held + 6, nullptr, 10));
}

class GlProcess {
public:
    explicit GlProcess(DdiKmt &kmt)
        : lock_(trace_, 'H'), send_lock_(trace_, 'S'), present_lock_(trace_, 'P'), lines_(memory_, log_, "avgl: "),
          slice_lock_(trace_, 'L'), opengl32_(threads_), order_(),
          ready_(kmt),
          presents_(memory_, present_thread_, handed_, shown_, present_lock_, ready_, surface_, chains_, lines_),
          root_(memory_, kmt, lock_, send_lock_, slice_lock_, lines_, surface_, threads_, opengl32_, presents_,
                av::glicd::gl_icd_binding, order_)
    {
        presents_.refuse();
        surface_.add_dc(&dc_, &window_, window_side, window_side);
    }

    GlIcdRoot    &root() { return root_; }
    RecordingLog &log() { return log_; }
    FakeOpengl32 &opengl32() { return opengl32_; }
    ScriptedThreadSlot &threads() { return threads_; }
    void         *dc() { return &dc_; }

private:
    MockPlatform          memory_;
    LockTrace             trace_;
    RecordingThreadLock   lock_;
    RecordingThreadLock   send_lock_;
    RecordingThreadLock   present_lock_;
    RecordingLog          log_;
    av::KeyedLog          lines_;
    RecordingThreadLock   slice_lock_;
    ScriptedWindowSurface surface_;
    av::ScriptedWindowChains chains_;
    ScriptedThreadSlot    threads_;
    FakeOpengl32          opengl32_;
    av::ScriptedAdapterOrder order_;
    av::ScriptedThread       present_thread_;
    av::CountedWakeSignal    handed_;
    av::CountedWakeSignal    shown_;
    av::glicd::BatchReady    ready_;
    av::glicd::GlPresentQueue presents_;
    GlIcdRoot             root_;
    int                   dc_ = 0;
    int                   window_ = 0;
};

bool host_renderer(const AvExecutorOps &ops, const std::uint8_t *uuid, char *out)
{
    const std::uint32_t    domain = ops.open_domain(ops.opaque, uuid, 0u, 0u, 0u, 0u, 0u);
    const AvContextOptions options = {0u, 0u, 0u, 0u, domain};
    AvExecutor *const      executor = ops.create(ops.opaque, AV_EXECUTOR_SUB_API_OPENGL, &options, nullptr);
    if (executor == nullptr) {
        if (domain != 0u) ops.close_domain(ops.opaque, domain);
        return false;
    }
    const std::uint8_t name[] = {0x81u, 0x3Eu};
    std::uint8_t       reply[renderer_bytes] = {};
    std::size_t        length = 0u;
    const std::uint32_t ran = ops.execute(ops.opaque, executor, av::glproto::kCmd_glGetString, name, sizeof name,
                                          reply, sizeof reply, &length);
    ops.destroy(ops.opaque, executor);
    ops.close_domain(ops.opaque, domain);
    if (ran != AV_EXECUTED || length < 2u || reply[0] != 1u || reply[1] >= 0x80u) return false;
    const std::size_t text = reply[1];
    if (2u + text > length) return false;
    std::memcpy(out, reply + 2u, text);
    out[text] = '\0';
    return true;
}

const WidestHostGpu &widest_gpu()
{
    static const WidestHostGpu gpu;
    return gpu;
}

// Asked before the executor library loads: the probe opens and terminates the GPU's EGL display, which the library
// would share once loaded.
const av::LentBlockAnswer &lent_block()
{
    static const av::LentBlockAnswer answer(widest_gpu().uuid());
    return answer;
}

const ExecutorLibraryFile &shared_library()
{
    static_cast<void>(widest_gpu());
    static_cast<void>(lent_block());
    static const ExecutorLibraryFile library(AV_EXECUTOR_LIBRARY);
    return library;
}

bool version_of(const char *version, unsigned &major, unsigned &minor)
{
    return std::sscanf(version, "%u.%u", &major, &minor) == 2;
}

}

TEST(fullstack_opengl_icd, a_context_on_the_host_gpu_clears_and_reads_back_through_the_arena)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  char expected_renderer[renderer_bytes] = {};
  CHECK(host_renderer(*library.ops(), gpu.uuid(), expected_renderer));
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    CHECK_EQ(gl.table_entries(), FakeOpengl32::full_table);

    using GetString = const GLubyte *(APIENTRY *)(GLenum);
    const auto *const renderer = reinterpret_cast<const char *>(gl.gl<GetString>(slot_get_string)(gl_renderer));
    const auto *const version = reinterpret_cast<const char *>(gl.gl<GetString>(slot_get_string)(gl_version));
    CHECK(renderer != nullptr && version != nullptr);
    if (renderer == nullptr || version == nullptr) return;
    std::fprintf(stderr, "host GL: %s / %s\n", renderer, version);
    CHECK(std::strcmp(renderer, expected_renderer) == 0);
    unsigned major = 0u, minor = 0u;
    CHECK(version_of(version, major, minor));
    CHECK(major >= 3u && (major < 4u || (major == 4u && minor <= 6u)));

    GLuint texture = 0u, framebuffer = 0u;
    gl.gl<void (APIENTRY *)(GLsizei, GLuint *)>(slot_gen_textures)(1, &texture);
    gl.gl<void (APIENTRY *)(GLenum, GLuint)>(slot_bind_texture)(gl_texture_2d, texture);
    gl.gl<void (APIENTRY *)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)>(
        slot_tex_image_2d)(gl_texture_2d, 0, static_cast<GLint>(gl_rgba), side, side, 0, gl_rgba,
                           gl_unsigned_byte, nullptr);
    using GenFramebuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using BindFramebuffer = void (APIENTRY *)(GLenum, GLuint);
    using FramebufferTexture2D = void (APIENTRY *)(GLenum, GLenum, GLenum, GLuint, GLint);
    using CheckFramebufferStatus = GLenum (APIENTRY *)(GLenum);
    reinterpret_cast<GenFramebuffers>(gl.get_proc_address("glGenFramebuffers"))(1, &framebuffer);
    reinterpret_cast<BindFramebuffer>(gl.get_proc_address("glBindFramebuffer"))(gl_framebuffer, framebuffer);
    reinterpret_cast<FramebufferTexture2D>(gl.get_proc_address("glFramebufferTexture2D"))(
        gl_framebuffer, gl_color_attachment0, gl_texture_2d, texture, 0);
    CHECK(texture != 0u && framebuffer != 0u);
    CHECK_EQ(reinterpret_cast<CheckFramebufferStatus>(gl.get_proc_address("glCheckFramebufferStatus"))(
                 gl_framebuffer), gl_framebuffer_complete);
    gl.gl<void (APIENTRY *)(GLfloat, GLfloat, GLfloat, GLfloat)>(slot_clear_color)(0.2f, 0.4f, 0.6f, 1.0f);
    gl.gl<void (APIENTRY *)(GLbitfield)>(slot_clear)(gl_color_buffer_bit);
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    static std::uint8_t pixels[side * side * 4u];
    std::memset(pixels, 0xEE, sizeof pixels);
    CHECK(sizeof pixels > pixel_blob_floor);
    gl.gl<void (APIENTRY *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)>(slot_read_pixels)(
        0, 0, side, side, gl_rgba, gl_unsigned_byte, pixels);
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    std::uint32_t wrong = 0u;
    for (std::uint32_t pixel = 0u; pixel < side * side; pixel++) {
        const std::uint8_t *const at = pixels + pixel * 4u;
        if (at[0] != 51u || at[1] != 102u || at[2] != 153u || at[3] != 255u) wrong++;
    }
    CHECK_EQ(wrong, 0u);

    char dump[4096] = {};
    av::StateWriter writer(dump, sizeof dump);
    process.root().report(writer);
    CHECK(std::strstr(writer.dump(), " arena=true ") != nullptr);
    CHECK_EQ(process.log().holding("no blob arena"), 0u);
    CHECK(process.root().invariants_hold());

    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context));
    CHECK(process.root().invariants_hold());
    for (std::uint32_t index = 0u; index < process.log().lines(); index++)
        std::fprintf(stderr, "%s\n", process.log().line(index)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, without_an_arena_a_texture_larger_than_every_room_goes_up_and_comes_back)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  rig.kmt().refuse_host_windows();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    constexpr GLsizei   wide = 1024, high = 512;
    constexpr std::size_t bytes = std::size_t{wide} * high * 4u;
    static std::uint8_t sent[bytes];
    static std::uint8_t back[bytes];
    for (std::size_t at = 0u; at < bytes; at++) sent[at] = static_cast<std::uint8_t>(at * 31u + at / 4093u);
    std::memset(back, 0xEE, sizeof back);
    GLuint texture = 0u, framebuffer = 0u;
    gl.gl<void (APIENTRY *)(GLsizei, GLuint *)>(slot_gen_textures)(1, &texture);
    gl.gl<void (APIENTRY *)(GLenum, GLuint)>(slot_bind_texture)(gl_texture_2d, texture);
    gl.gl<void (APIENTRY *)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)>(
        slot_tex_image_2d)(gl_texture_2d, 0, static_cast<GLint>(gl_rgba), wide, high, 0, gl_rgba, gl_unsigned_byte,
                           sent);
    using GenFramebuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using BindFramebuffer = void (APIENTRY *)(GLenum, GLuint);
    using FramebufferTexture2D = void (APIENTRY *)(GLenum, GLenum, GLenum, GLuint, GLint);
    reinterpret_cast<GenFramebuffers>(gl.get_proc_address("glGenFramebuffers"))(1, &framebuffer);
    reinterpret_cast<BindFramebuffer>(gl.get_proc_address("glBindFramebuffer"))(gl_framebuffer, framebuffer);
    reinterpret_cast<FramebufferTexture2D>(gl.get_proc_address("glFramebufferTexture2D"))(
        gl_framebuffer, gl_color_attachment0, gl_texture_2d, texture, 0);
    gl.gl<void (APIENTRY *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)>(slot_read_pixels)(
        0, 0, wide, high, gl_rgba, gl_unsigned_byte, back);
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    std::size_t wrong = 0u;
    for (std::size_t at = 0u; at < bytes; at++) wrong += sent[at] != back[at] ? 1u : 0u;
    CHECK_EQ(wrong, 0u);

    char dump[4096] = {};
    av::StateWriter writer(dump, sizeof dump);
    process.root().report(writer);
    CHECK(std::strstr(writer.dump(), " arena=false ") != nullptr);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context));
    for (std::uint32_t index = 0u; index < process.log().lines(); index++)
        std::fprintf(stderr, "%s\n", process.log().line(index)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, a_legacy_context_draws_the_fixed_function_pipeline_through_a_display_list)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));

    GLint mask = 0;
    gl.gl<void (APIENTRY *)(GLenum, GLint *)>(slot_get_integerv)(0x9126u , &mask);
    using GetString = const GLubyte *(APIENTRY *)(GLenum);
    const auto *const version = reinterpret_cast<const char *>(gl.gl<GetString>(slot_get_string)(gl_version));
    std::fprintf(stderr, "legacy context: mask 0x%x, %s\n", static_cast<unsigned>(mask),
                 version != nullptr ? version : "(none)");
    if (mask != 2) {
        std::fprintf(stderr, "host grants no compatibility profile; nothing to draw\n");
        CHECK(gl.make_current(nullptr, nullptr));
        CHECK(gl.delete_context(context));
        return;
    }

    GLuint texture = 0u, framebuffer = 0u;
    gl.gl<void (APIENTRY *)(GLsizei, GLuint *)>(slot_gen_textures)(1, &texture);
    gl.gl<void (APIENTRY *)(GLenum, GLuint)>(slot_bind_texture)(gl_texture_2d, texture);
    gl.gl<void (APIENTRY *)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)>(
        slot_tex_image_2d)(gl_texture_2d, 0, static_cast<GLint>(gl_rgba), side, side, 0, gl_rgba,
                           gl_unsigned_byte, nullptr);
    using GenFramebuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using BindFramebuffer = void (APIENTRY *)(GLenum, GLuint);
    using FramebufferTexture2D = void (APIENTRY *)(GLenum, GLenum, GLenum, GLuint, GLint);
    reinterpret_cast<GenFramebuffers>(gl.get_proc_address("glGenFramebuffers"))(1, &framebuffer);
    reinterpret_cast<BindFramebuffer>(gl.get_proc_address("glBindFramebuffer"))(gl_framebuffer, framebuffer);
    reinterpret_cast<FramebufferTexture2D>(gl.get_proc_address("glFramebufferTexture2D"))(
        gl_framebuffer, gl_color_attachment0, gl_texture_2d, texture, 0);
    gl.gl<void (APIENTRY *)(GLint, GLint, GLsizei, GLsizei)>(305u )(0, 0, side, side);

    gl.gl<void (APIENTRY *)(GLenum)>(slot_matrix_mode)(0x1701u );
    gl.gl<void (APIENTRY *)()>(slot_load_identity)();
    gl.gl<void (APIENTRY *)(GLenum)>(slot_matrix_mode)(0x1700u );
    gl.gl<void (APIENTRY *)()>(slot_load_identity)();
    gl.gl<void (APIENTRY *)(GLfloat, GLfloat, GLfloat, GLfloat)>(slot_clear_color)(0.0f, 0.0f, 0.0f, 1.0f);
    gl.gl<void (APIENTRY *)(GLbitfield)>(slot_clear)(gl_color_buffer_bit);

    const GLuint list = gl.gl<GLuint (APIENTRY *)(GLsizei)>(slot_gen_lists)(1);
    CHECK(list != 0u);
    gl.gl<void (APIENTRY *)(GLuint, GLenum)>(slot_new_list)(list, 0x1300u );
    gl.gl<void (APIENTRY *)(GLenum)>(slot_begin)(0x0004u );
    gl.gl<void (APIENTRY *)(GLfloat, GLfloat, GLfloat)>(slot_color_3f)(1.0f, 0.0f, 0.0f);
    gl.gl<void (APIENTRY *)(GLfloat, GLfloat)>(slot_vertex_2f)(-1.0f, -1.0f);
    gl.gl<void (APIENTRY *)(GLfloat, GLfloat)>(slot_vertex_2f)(3.0f, -1.0f);
    gl.gl<void (APIENTRY *)(GLfloat, GLfloat)>(slot_vertex_2f)(-1.0f, 3.0f);
    gl.gl<void (APIENTRY *)()>(slot_end)();
    gl.gl<void (APIENTRY *)()>(slot_end_list)();
    gl.gl<void (APIENTRY *)(GLuint)>(slot_call_list)(list);
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);

    static std::uint8_t pixels[side * side * 4u];
    std::memset(pixels, 0xEE, sizeof pixels);
    gl.gl<void (APIENTRY *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)>(slot_read_pixels)(
        0, 0, side, side, gl_rgba, gl_unsigned_byte, pixels);
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    std::uint32_t wrong = 0u;
    for (std::uint32_t pixel = 0u; pixel < side * side; pixel++) {
        const std::uint8_t *const at = pixels + pixel * 4u;
        if (at[0] != 255u || at[1] != 0u || at[2] != 0u || at[3] != 255u) wrong++;
    }
    CHECK_EQ(wrong, 0u);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, a_framebuffer_name_made_in_one_context_binds_an_incomplete_framebuffer_in_another_of_its_share_group)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const first = gl.create_context(process.dc());
    void *const second = gl.create_context(process.dc());
    CHECK(first != nullptr && second != nullptr);
    CHECK(gl.share_lists(first, second));
    using GenFramebuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using BindFramebuffer = void (APIENTRY *)(GLenum, GLuint);
    using IsFramebuffer = GLboolean (APIENTRY *)(GLuint);
    using FramebufferTexture2D = void (APIENTRY *)(GLenum, GLenum, GLenum, GLuint, GLint);
    using CheckFramebufferStatus = GLenum (APIENTRY *)(GLenum);
    CHECK(gl.make_current(process.dc(), first));
    const auto gen = reinterpret_cast<GenFramebuffers>(gl.get_proc_address("glGenFramebuffers"));
    const auto bind = reinterpret_cast<BindFramebuffer>(gl.get_proc_address("glBindFramebuffer"));
    const auto is = reinterpret_cast<IsFramebuffer>(gl.get_proc_address("glIsFramebuffer"));
    const auto attach = reinterpret_cast<FramebufferTexture2D>(gl.get_proc_address("glFramebufferTexture2D"));
    const auto status = reinterpret_cast<CheckFramebufferStatus>(gl.get_proc_address("glCheckFramebufferStatus"));
    GLuint texture = 0u, framebuffer = 0u;
    gl.gl<void (APIENTRY *)(GLsizei, GLuint *)>(slot_gen_textures)(1, &texture);
    gl.gl<void (APIENTRY *)(GLenum, GLuint)>(slot_bind_texture)(gl_texture_2d, texture);
    gl.gl<void (APIENTRY *)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)>(
        slot_tex_image_2d)(gl_texture_2d, 0, static_cast<GLint>(gl_rgba), side, side, 0, gl_rgba,
                           gl_unsigned_byte, nullptr);
    gen(1, &framebuffer);
    bind(gl_framebuffer, framebuffer);
    attach(gl_framebuffer, gl_color_attachment0, gl_texture_2d, texture, 0);
    CHECK(framebuffer != 0u);
    CHECK_EQ(status(gl_framebuffer), gl_framebuffer_complete);
    CHECK_EQ(is(framebuffer), 1u);
    bind(gl_framebuffer, 0u);
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK(gl.make_current(process.dc(), second));
    CHECK_EQ(is(framebuffer), 0u);
    bind(gl_framebuffer, framebuffer);
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    const GLenum other = status(gl_framebuffer);
    std::fprintf(stderr, "second context: framebuffer %u is 0x%x\n", framebuffer, other);
    CHECK(other != gl_framebuffer_complete);
    CHECK_EQ(is(framebuffer), 1u);
    GLuint next = 0u;
    gen(1, &next);
    CHECK(next != 0u && next != framebuffer);
    bind(gl_framebuffer, 0u);
    CHECK(gl.make_current(process.dc(), first));
    bind(gl_framebuffer, framebuffer);
    CHECK_EQ(status(gl_framebuffer), gl_framebuffer_complete);
    bind(gl_framebuffer, 0u);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(second));
    CHECK(gl.delete_context(first)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, a_coherent_persistent_write_and_a_buffer_sub_data_reach_a_copy_on_the_host_gpu)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const av::LentBlockAnswer &lent = lent_block();
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    using GenBuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using BindBuffer = void (APIENTRY *)(GLenum, GLuint);
    using BufferStorage = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLbitfield);
    using MapBufferRange = void *(APIENTRY *)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using CopyBufferSubData = void (APIENTRY *)(GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr);
    using BufferSubData = void (APIENTRY *)(GLenum, GLintptr, GLsizeiptr, const void *);
    using GetBufferSubData = void (APIENTRY *)(GLenum, GLintptr, GLsizeiptr, void *);
    const auto gen = reinterpret_cast<GenBuffers>(gl.get_proc_address("glGenBuffers"));
    const auto bind = reinterpret_cast<BindBuffer>(gl.get_proc_address("glBindBuffer"));
    const auto storage = reinterpret_cast<BufferStorage>(gl.get_proc_address("glBufferStorage"));
    const auto map = reinterpret_cast<MapBufferRange>(gl.get_proc_address("glMapBufferRange"));
    const auto copy = reinterpret_cast<CopyBufferSubData>(gl.get_proc_address("glCopyBufferSubData"));
    const auto write = reinterpret_cast<BufferSubData>(gl.get_proc_address("glBufferSubData"));
    const auto read = reinterpret_cast<GetBufferSubData>(gl.get_proc_address("glGetBufferSubData"));
    constexpr GLenum copy_read = 0x8F36u, copy_write = 0x8F37u;
    constexpr GLbitfield map_write = 0x0002u, map_read = 0x0001u, persistent = 0x0040u, coherent = 0x0080u,
                         dynamic = 0x0100u;
    constexpr GLsizeiptr length = 4096;
    GLuint buffers[2] = {};
    gen(2, buffers);
    bind(copy_read, buffers[0]);
    storage(copy_read, length, nullptr, dynamic | map_read | map_write | persistent | coherent);
    bind(copy_write, buffers[1]);
    storage(copy_write, length, nullptr, 0u);
    auto *const mapped = static_cast<std::uint8_t *>(map(copy_read, 0, length, map_write | persistent | coherent));
    CHECK(mapped != nullptr);
    if (mapped == nullptr) return;
    for (GLsizeiptr at = 0; at < length; at++) mapped[at] = static_cast<std::uint8_t>(at * 13 + 5);
    copy(copy_read, copy_write, 0, 0, length);
    static std::uint8_t back[length];
    std::memset(back, 0, sizeof back);
    read(copy_write, 0, length, back);
    std::uint32_t wrong = 0u;
    for (GLsizeiptr at = 0; at < length; at++) wrong += back[at] != static_cast<std::uint8_t>(at * 13 + 5) ? 1u : 0u;
    CHECK_EQ(wrong, 0u);
    const std::uint8_t written[8] = {0xA1u, 0xA2u, 0xA3u, 0xA4u, 0xA5u, 0xA6u, 0xA7u, 0xA8u};
    write(copy_read, 64, sizeof written, written);
    copy(copy_read, copy_write, 0, 0, length);
    read(copy_write, 0, length, back);
    CHECK(std::memcmp(back + 64, written, sizeof written) == 0);
    CHECK_EQ(back[63], static_cast<std::uint8_t>(63 * 13 + 5));
    CHECK_EQ(back[72], static_cast<std::uint8_t>(72 * 13 + 5));
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    char dump[8192] = {};
    av::StateWriter writer(dump, sizeof dump);
    process.root().report(writer);
    const char *const sliced = std::strstr(writer.dump(), "sliced_buffers/0 ");
    CHECK(sliced != nullptr);
    if (sliced != nullptr) {
      const bool granted = std::strncmp(sliced, "sliced_buffers/0 granted=true ", 30u) == 0;
      CHECK_EQ(granted, lent.asked() && lent.taken());
      CHECK_EQ(held_slices(sliced), granted ? 1u : 0u);
      std::fprintf(stderr, "the host GL %s a lent block as a memory object: slices %s\n",
                   !lent.asked() ? "was not asked about" : lent.taken() ? "takes" : "refuses",
                   granted ? "granted" : "withheld");
    }
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, a_host_copy_into_a_persistent_map_and_client_writes_beside_it_all_survive_on_the_host_gpu)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    using GenBuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using DeleteBuffers = void (APIENTRY *)(GLsizei, const GLuint *);
    using BindBuffer = void (APIENTRY *)(GLenum, GLuint);
    using BufferStorage = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLbitfield);
    using MapBufferRange = void *(APIENTRY *)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using UnmapBuffer = GLboolean (APIENTRY *)(GLenum);
    using CopyBufferSubData = void (APIENTRY *)(GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr);
    using GetBufferSubData = void (APIENTRY *)(GLenum, GLintptr, GLsizeiptr, void *);
    using FenceSync = GLsync (APIENTRY *)(GLenum, GLbitfield);
    using ClientWaitSync = GLenum (APIENTRY *)(GLsync, GLbitfield, GLuint64);
    using DeleteSync = void (APIENTRY *)(GLsync);
    const auto gen = reinterpret_cast<GenBuffers>(gl.get_proc_address("glGenBuffers"));
    const auto drop = reinterpret_cast<DeleteBuffers>(gl.get_proc_address("glDeleteBuffers"));
    const auto bind = reinterpret_cast<BindBuffer>(gl.get_proc_address("glBindBuffer"));
    const auto storage = reinterpret_cast<BufferStorage>(gl.get_proc_address("glBufferStorage"));
    const auto map = reinterpret_cast<MapBufferRange>(gl.get_proc_address("glMapBufferRange"));
    const auto unmap = reinterpret_cast<UnmapBuffer>(gl.get_proc_address("glUnmapBuffer"));
    const auto copy = reinterpret_cast<CopyBufferSubData>(gl.get_proc_address("glCopyBufferSubData"));
    const auto read = reinterpret_cast<GetBufferSubData>(gl.get_proc_address("glGetBufferSubData"));
    const auto fence = reinterpret_cast<FenceSync>(gl.get_proc_address("glFenceSync"));
    const auto wait = reinterpret_cast<ClientWaitSync>(gl.get_proc_address("glClientWaitSync"));
    const auto drop_sync = reinterpret_cast<DeleteSync>(gl.get_proc_address("glDeleteSync"));
    constexpr GLenum copy_read = 0x8F36u, copy_write = 0x8F37u, array_buffer = 0x8892u;
    constexpr GLenum sync_gpu_commands_complete = 0x9117u, already_signaled = 0x911Au, condition_satisfied = 0x911Cu;
    constexpr GLbitfield map_read = 0x0001u, map_write = 0x0002u, persistent = 0x0040u, coherent = 0x0080u,
                         dynamic = 0x0100u, sync_flush_commands = 0x0001u;
    constexpr GLsizeiptr length = 4096;
    constexpr GLintptr   client_first = 0, host_copied = 1024, client_second = 2048, span = 256, copied = 512;
    constexpr GLbitfield accesses[] = {map_write | persistent | coherent, map_read | map_write | persistent | coherent};
    static std::uint8_t before[length], source[length], back[length];
    for (GLsizeiptr at = 0; at < length; at++) {
      before[at] = static_cast<std::uint8_t>(at * 13 + 5);
      source[at] = static_cast<std::uint8_t>(at * 7 + 101);
    }
    for (const GLbitfield access : accesses) {
      GLuint buffers[3] = {};
      gen(3, buffers);
      bind(array_buffer, buffers[0]);
      storage(array_buffer, length, before, dynamic | map_read | map_write | persistent | coherent);
      bind(copy_read, buffers[1]);
      storage(copy_read, length, source, 0u);
      bind(copy_write, buffers[2]);
      storage(copy_write, length, nullptr, 0u);
      auto *const mapped = static_cast<std::uint8_t *>(map(array_buffer, 0, length, access));
      CHECK(mapped != nullptr);
      if (mapped == nullptr) return;
      std::memset(mapped + client_first, 0x11, span);
      bind(copy_write, buffers[0]);
      copy(copy_read, copy_write, host_copied, host_copied, copied);
      std::memset(mapped + client_second, 0x22, span);
      bind(copy_read, buffers[0]);
      bind(copy_write, buffers[2]);
      copy(copy_read, copy_write, 0, 0, length);
      std::memset(back, 0, sizeof back);
      read(copy_write, 0, length, back);
      std::uint32_t wrong = 0u;
      for (GLintptr at = 0; at < length; at++) {
        const std::uint8_t want = at < client_first + span                         ? std::uint8_t{0x11u}
                                  : at >= host_copied && at < host_copied + copied   ? source[at]
                                  : at >= client_second && at < client_second + span ? std::uint8_t{0x22u}
                                                                                     : before[at];
        wrong += back[at] != want ? 1u : 0u;
      }
      CHECK_EQ(wrong, 0u);
      GLsync const done = fence(sync_gpu_commands_complete, 0u);
      CHECK(done != nullptr);
      const GLenum waited = wait(done, sync_flush_commands, 5'000'000'000ull);
      CHECK(waited == already_signaled || waited == condition_satisfied);
      drop_sync(done);
      if ((access & map_read) != 0u)
        CHECK(std::memcmp(mapped + host_copied, source + host_copied, static_cast<std::size_t>(copied)) == 0);
      mapped[host_copied] = before[host_copied];
      copy(copy_read, copy_write, 0, 0, length);
      read(copy_write, 0, length, back);
      CHECK_EQ(back[host_copied], before[host_copied]);
      CHECK_EQ(back[host_copied + 1], source[host_copied + 1]);
      CHECK_EQ(back[client_second], 0x22u);
      CHECK_EQ(back[client_first], 0x11u);
      CHECK(unmap(array_buffer) == 1u);
      drop(3, buffers);
      CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    }
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, a_fence_the_client_sees_signaled_through_get_synciv_shows_a_host_copy_in_a_coherent_persistent_map)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    using GenBuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using DeleteBuffers = void (APIENTRY *)(GLsizei, const GLuint *);
    using BindBuffer = void (APIENTRY *)(GLenum, GLuint);
    using BufferStorage = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLbitfield);
    using MapBufferRange = void *(APIENTRY *)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using UnmapBuffer = GLboolean (APIENTRY *)(GLenum);
    using CopyBufferSubData = void (APIENTRY *)(GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr);
    using FenceSync = GLsync (APIENTRY *)(GLenum, GLbitfield);
    using Flush = void (APIENTRY *)();
    using GetSynciv = void (APIENTRY *)(GLsync, GLenum, GLsizei, GLsizei *, GLint *);
    using DeleteSync = void (APIENTRY *)(GLsync);
    const auto gen = reinterpret_cast<GenBuffers>(gl.get_proc_address("glGenBuffers"));
    const auto drop = reinterpret_cast<DeleteBuffers>(gl.get_proc_address("glDeleteBuffers"));
    const auto bind = reinterpret_cast<BindBuffer>(gl.get_proc_address("glBindBuffer"));
    const auto storage = reinterpret_cast<BufferStorage>(gl.get_proc_address("glBufferStorage"));
    const auto map = reinterpret_cast<MapBufferRange>(gl.get_proc_address("glMapBufferRange"));
    const auto unmap = reinterpret_cast<UnmapBuffer>(gl.get_proc_address("glUnmapBuffer"));
    const auto copy = reinterpret_cast<CopyBufferSubData>(gl.get_proc_address("glCopyBufferSubData"));
    const auto fence = reinterpret_cast<FenceSync>(gl.get_proc_address("glFenceSync"));
    const auto flush = gl.gl<Flush>(slot_flush);
    const auto status_of = reinterpret_cast<GetSynciv>(gl.get_proc_address("glGetSynciv"));
    const auto drop_sync = reinterpret_cast<DeleteSync>(gl.get_proc_address("glDeleteSync"));
    constexpr GLenum copy_read = 0x8F36u, copy_write = 0x8F37u, sync_gpu_commands_complete = 0x9117u,
                     sync_status = 0x9114u;
    constexpr GLint  signaled = 0x9119;
    constexpr GLbitfield map_read = 0x0001u, map_write = 0x0002u, persistent = 0x0040u, coherent = 0x0080u;
    constexpr GLsizeiptr length = 4096;
    constexpr GLintptr   host_copied = 1024, copied = 512;
    constexpr std::uint32_t most_polls = 200'000u;
    static std::uint8_t before[length], source[length];
    for (GLsizeiptr at = 0; at < length; at++) {
      before[at] = static_cast<std::uint8_t>(at * 13 + 5);
      source[at] = static_cast<std::uint8_t>(at * 7 + 101);
    }
    GLuint buffers[2] = {};
    gen(2, buffers);
    bind(copy_write, buffers[0]);
    storage(copy_write, length, before, map_read | map_write | persistent | coherent);
    bind(copy_read, buffers[1]);
    storage(copy_read, length, source, 0u);
    auto *const mapped =
        static_cast<std::uint8_t *>(map(copy_write, 0, length, map_read | map_write | persistent | coherent));
    CHECK(mapped != nullptr);
    if (mapped == nullptr) return;
    CHECK(std::memcmp(mapped, before, static_cast<std::size_t>(length)) == 0);
    copy(copy_read, copy_write, host_copied, host_copied, copied);
    GLsync const done = fence(sync_gpu_commands_complete, 0u);
    CHECK(done != nullptr);
    flush();
    GLint         status = 0;
    std::uint32_t polls = 0u;
    while (status != signaled && polls++ < most_polls) status_of(done, sync_status, 1, nullptr, &status);
    CHECK_EQ(status, signaled);
    drop_sync(done);
    CHECK(std::memcmp(mapped + host_copied, source + host_copied, static_cast<std::size_t>(copied)) == 0);
    CHECK(std::memcmp(mapped, before, static_cast<std::size_t>(host_copied)) == 0);
    CHECK(unmap(copy_write) == 1u);
    drop(2, buffers);
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, buffer_data_on_a_mapped_buffer_ends_the_map_and_nothing_written_into_it_reaches_the_new_store)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    using GenBuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using DeleteBuffers = void (APIENTRY *)(GLsizei, const GLuint *);
    using BindBuffer = void (APIENTRY *)(GLenum, GLuint);
    using BufferData = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLenum);
    using MapBufferRange = void *(APIENTRY *)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using UnmapBuffer = GLboolean (APIENTRY *)(GLenum);
    using GetBufferSubData = void (APIENTRY *)(GLenum, GLintptr, GLsizeiptr, void *);
    const auto gen = reinterpret_cast<GenBuffers>(gl.get_proc_address("glGenBuffers"));
    const auto drop = reinterpret_cast<DeleteBuffers>(gl.get_proc_address("glDeleteBuffers"));
    const auto bind = reinterpret_cast<BindBuffer>(gl.get_proc_address("glBindBuffer"));
    const auto data = reinterpret_cast<BufferData>(gl.get_proc_address("glBufferData"));
    const auto map = reinterpret_cast<MapBufferRange>(gl.get_proc_address("glMapBufferRange"));
    const auto unmap = reinterpret_cast<UnmapBuffer>(gl.get_proc_address("glUnmapBuffer"));
    const auto read = reinterpret_cast<GetBufferSubData>(gl.get_proc_address("glGetBufferSubData"));
    const auto error = gl.gl<GLenum (APIENTRY *)()>(slot_get_error);
    constexpr GLenum     array_buffer = 0x8892u, static_draw = 0x88E4u, invalid_operation = 0x0502u;
    constexpr GLbitfield map_read = 0x0001u, map_write = 0x0002u;
    constexpr GLsizeiptr length = 4096;
    static std::uint8_t before[length], after[length], back[length];
    for (GLsizeiptr at = 0; at < length; at++) {
      before[at] = static_cast<std::uint8_t>(at * 13 + 5);
      after[at] = static_cast<std::uint8_t>(at * 7 + 101);
    }
    GLuint buffer = 0u;
    gen(1, &buffer);
    bind(array_buffer, buffer);
    data(array_buffer, length, before, static_draw);
    auto *const mapped = static_cast<std::uint8_t *>(map(array_buffer, 0, length, map_read | map_write));
    CHECK(mapped != nullptr);
    if (mapped == nullptr) return;
    CHECK(std::memcmp(mapped, before, static_cast<std::size_t>(length)) == 0);
    std::memset(mapped, 0x5A, static_cast<std::size_t>(length));
    data(array_buffer, length, after, static_draw);
    CHECK_EQ(error(), 0u);
    CHECK(unmap(array_buffer) == 0u);
    CHECK_EQ(error(), invalid_operation);
    std::memset(back, 0, sizeof back);
    read(array_buffer, 0, length, back);
    CHECK(std::memcmp(back, after, static_cast<std::size_t>(length)) == 0);
    auto *const again = static_cast<std::uint8_t *>(map(array_buffer, 0, length, map_read));
    CHECK(again != nullptr);
    if (again != nullptr) CHECK(std::memcmp(again, after, static_cast<std::size_t>(length)) == 0);
    CHECK(unmap(array_buffer) == 1u);
    drop(1, &buffer);
    CHECK_EQ(error(), 0u);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, buffer_sub_data_past_the_staging_ring_and_a_non_coherent_write_after_a_barrier_reach_the_host_gpu)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    using GenBuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using BindBuffer = void (APIENTRY *)(GLenum, GLuint);
    using BufferStorage = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLbitfield);
    using MapBufferRange = void *(APIENTRY *)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using CopyBufferSubData = void (APIENTRY *)(GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr);
    using BufferSubData = void (APIENTRY *)(GLenum, GLintptr, GLsizeiptr, const void *);
    using GetBufferSubData = void (APIENTRY *)(GLenum, GLintptr, GLsizeiptr, void *);
    using MemoryBarrier = void (APIENTRY *)(GLbitfield);
    const auto gen = reinterpret_cast<GenBuffers>(gl.get_proc_address("glGenBuffers"));
    const auto bind = reinterpret_cast<BindBuffer>(gl.get_proc_address("glBindBuffer"));
    const auto storage = reinterpret_cast<BufferStorage>(gl.get_proc_address("glBufferStorage"));
    const auto map = reinterpret_cast<MapBufferRange>(gl.get_proc_address("glMapBufferRange"));
    const auto copy = reinterpret_cast<CopyBufferSubData>(gl.get_proc_address("glCopyBufferSubData"));
    const auto write = reinterpret_cast<BufferSubData>(gl.get_proc_address("glBufferSubData"));
    const auto read = reinterpret_cast<GetBufferSubData>(gl.get_proc_address("glGetBufferSubData"));
    const auto barrier = reinterpret_cast<MemoryBarrier>(gl.get_proc_address("glMemoryBarrier"));
    CHECK(barrier != nullptr);
    if (barrier == nullptr) return;
    constexpr GLenum copy_read = 0x8F36u, copy_write = 0x8F37u;
    constexpr GLbitfield map_write = 0x0002u, map_read = 0x0001u, persistent = 0x0040u, dynamic = 0x0100u;
    constexpr GLbitfield client_mapped_buffer_barrier = 0x4000u;
    constexpr GLsizeiptr length = 1 << 20;
    constexpr GLsizeiptr piece = 48 * 1024;
    GLuint buffers[2] = {};
    gen(2, buffers);
    bind(copy_read, buffers[0]);
    storage(copy_read, length, nullptr, dynamic | map_read | map_write | persistent);
    bind(copy_write, buffers[1]);
    storage(copy_write, length, nullptr, dynamic);
    static std::uint8_t source[piece];
    static std::uint8_t back[length];
    static std::uint8_t expected[length];
    std::memset(expected, 0, sizeof expected);
    for (std::uint32_t round = 0u; round < 160u; round++) {
        for (GLsizeiptr at = 0; at < piece; at++) source[at] = static_cast<std::uint8_t>(round * 7u + static_cast<std::uint32_t>(at));
        const GLintptr offset = static_cast<GLintptr>((round * 37u) % 20u) * piece;
        write(copy_read, offset, piece, source);
        std::memcpy(expected + offset, source, piece);
    }
    copy(copy_read, copy_write, 0, 0, length);
    read(copy_write, 0, length, back);
    std::uint32_t wrong = 0u;
    for (GLsizeiptr at = 0; at < length; at++) wrong += back[at] != expected[at] ? 1u : 0u;
    CHECK_EQ(wrong, 0u);
    auto *const mapped = static_cast<std::uint8_t *>(map(copy_read, 0, length, map_write | persistent));
    CHECK(mapped != nullptr);
    if (mapped == nullptr) return;
    for (GLsizeiptr at = 0; at < 4096; at++) mapped[at] = static_cast<std::uint8_t>(at * 11 + 3);
    barrier(client_mapped_buffer_barrier);
    copy(copy_read, copy_write, 0, 0, 4096);
    read(copy_write, 0, 4096, back);
    wrong = 0u;
    for (GLsizeiptr at = 0; at < 4096; at++) wrong += back[at] != static_cast<std::uint8_t>(at * 11 + 3) ? 1u : 0u;
    CHECK_EQ(wrong, 0u);
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    char dump[8192] = {};
    av::StateWriter writer(dump, sizeof dump);
    process.root().report(writer);
    const char *const sliced = std::strstr(writer.dump(), "sliced_buffers");
    CHECK(sliced != nullptr);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, the_gl_probe_passes_every_step_on_the_host_gpu)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    CHECK(process.opengl32().load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    av::Opengl32GlEntry gl(process.opengl32(), process.threads(), process.dc(), window_side, window_side);
    av::MockPlatform report_memory;
    av::GuestReport     report(report_memory, "avglprobe");
    av::DirectoryImageSink images(AV_IMAGE_DIR);
    av::GlProbe         probe(rig.kmt(), report, gl, images);
    probe.run();
    report.finish();
    std::fprintf(stderr, "%s", report.text());
    CHECK_EQ(report.failed(), 0u);
    CHECK_EQ(report.passed(), 12u);
    CHECK(std::strstr(report.text(), "ok opengl.draw 1024\n") != nullptr);
    CHECK(std::strstr(report.text(), "ok opengl.share 4\n") != nullptr);
    CHECK(std::strstr(report.text(), "ok opengl.busy 170\n") != nullptr);
    CHECK(std::strstr(report.text(), "ok opengl.lost 33363\n") != nullptr);
    CHECK(std::strstr(report.text(), "ok opengl.recreated 1024\n") != nullptr);
    CHECK(process.root().invariants_hold());
    for (std::uint32_t index = 0u; index < process.log().lines(); index++)
        std::fprintf(stderr, "%s\n", process.log().line(index)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

namespace {

class ConditionalRenderReplay {
public:
    explicit ConditionalRenderReplay(FakeOpengl32 &gl) : gl_(gl) {}

    template <typename Function>
    Function proc(const char *name) const
    {
        static constexpr struct { const char *name; std::uint32_t slot; } slots[] = {
            {"glTexImage2D", 183u}, {"glBindTexture", 307u}, {"glGenTextures", 328u}, {"glBegin", 7u},
            {"glColor3f", 13u}, {"glVertex3f", 136u}, {"glEnd", 43u}, {"glClearColor", 206u}, {"glClear", 203u},
            {"glEnable", 215u}, {"glDisable", 214u}, {"glDepthFunc", 245u}, {"glColorMask", 210u},
            {"glDepthMask", 211u}, {"glFinish", 216u}, {"glReadPixels", 256u}, {"glGetError", 261u},
        };
        for (const auto &row : slots)
            if (std::strcmp(row.name, name) == 0) return gl_.gl<Function>(row.slot);
        return reinterpret_cast<Function>(gl_.get_proc_address(name));
    }

    bool prepare()
    {
        using GenTextures = void (APIENTRY *)(GLsizei, GLuint *);
        using Bind = void (APIENTRY *)(GLenum, GLuint);
        using TexImage = void (APIENTRY *)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
        using Attach = void (APIENTRY *)(GLenum, GLenum, GLenum, GLuint, GLint);
        using Storage = void (APIENTRY *)(GLenum, GLenum, GLsizei, GLsizei);
        using AttachRenderbuffer = void (APIENTRY *)(GLenum, GLenum, GLenum, GLuint);
        GLuint texture = 0u, framebuffer = 0u, depth = 0u;
        proc<GenTextures>("glGenTextures")(1, &texture);
        proc<Bind>("glBindTexture")(gl_texture_2d, texture);
        proc<TexImage>("glTexImage2D")(gl_texture_2d, 0, static_cast<GLint>(gl_rgba), side, side, 0, gl_rgba,
                                       gl_unsigned_byte, nullptr);
        proc<GenTextures>("glGenFramebuffers")(1, &framebuffer);
        proc<Bind>("glBindFramebuffer")(gl_framebuffer, framebuffer);
        proc<Attach>("glFramebufferTexture2D")(gl_framebuffer, gl_color_attachment0, gl_texture_2d, texture, 0);
        proc<GenTextures>("glGenRenderbuffers")(1, &depth);
        proc<Bind>("glBindRenderbuffer")(0x8D41u, depth);
        proc<Storage>("glRenderbufferStorage")(0x8D41u, 0x81A6u, side, side);
        proc<AttachRenderbuffer>("glFramebufferRenderbuffer")(gl_framebuffer, 0x8D00u, 0x8D41u, depth);
        gl_.gl<void (APIENTRY *)(GLint, GLint, GLsizei, GLsizei)>(305u)(0, 0, side, side);
        return proc<GLenum (APIENTRY *)(GLenum)>("glCheckFramebufferStatus")(gl_framebuffer) == gl_framebuffer_complete;
    }

    void quad(GLfloat x0, GLfloat y0, GLfloat x1, GLfloat y1, GLfloat z, GLfloat r, GLfloat g, GLfloat b) const
    {
        proc<void (APIENTRY *)(GLenum)>("glBegin")(0x0007u);
        proc<void (APIENTRY *)(GLfloat, GLfloat, GLfloat)>("glColor3f")(r, g, b);
        const auto vertex = proc<void (APIENTRY *)(GLfloat, GLfloat, GLfloat)>("glVertex3f");
        vertex(x0, y0, z);
        vertex(x1, y0, z);
        vertex(x1, y1, z);
        vertex(x0, y1, z);
        proc<void (APIENTRY *)()>("glEnd")();
    }

    bool run(GLenum type, GLenum mode, bool inverted_expected, std::uint8_t (&left)[4], std::uint8_t (&right)[4]) const
    {
        const auto enable = proc<void (APIENTRY *)(GLenum)>("glEnable");
        const auto disable = proc<void (APIENTRY *)(GLenum)>("glDisable");
        proc<void (APIENTRY *)(GLfloat, GLfloat, GLfloat, GLfloat)>("glClearColor")(0.0f, 0.0f, 0.0f, 1.0f);
        proc<void (APIENTRY *)(GLbitfield)>("glClear")(0x4100u);
        enable(0x0B71u);
        proc<void (APIENTRY *)(GLenum)>("glDepthFunc")(0x0201u);
        quad(-1.0f, -1.0f, 1.0f, 1.0f, 0.0f, 0.3f, 0.3f, 0.3f);
        GLuint queries[2] = {};
        proc<void (APIENTRY *)(GLsizei, GLuint *)>("glGenQueries")(2, queries);
        const auto color_mask = proc<void (APIENTRY *)(GLboolean, GLboolean, GLboolean, GLboolean)>("glColorMask");
        const auto depth_mask = proc<void (APIENTRY *)(GLboolean)>("glDepthMask");
        const auto begin = proc<void (APIENTRY *)(GLenum, GLuint)>("glBeginQuery");
        const auto end = proc<void (APIENTRY *)(GLenum)>("glEndQuery");
        color_mask(0, 0, 0, 0);
        depth_mask(0);
        begin(type, queries[0]);
        quad(-0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 1.0f, 1.0f, 1.0f);
        end(type);
        begin(type, queries[1]);
        quad(-0.5f, -0.5f, 0.5f, 0.5f, 0.5f, 1.0f, 1.0f, 1.0f);
        end(type);
        color_mask(1, 1, 1, 1);
        depth_mask(1);
        disable(0x0B71u);
        proc<void (APIENTRY *)()>("glFinish")();
        const auto begin_conditional = proc<void (APIENTRY *)(GLuint, GLenum)>("glBeginConditionalRender");
        const auto end_conditional = proc<void (APIENTRY *)()>("glEndConditionalRender");
        begin_conditional(queries[0], mode);
        quad(-0.9f, -0.5f, -0.1f, 0.5f, 0.0f, 1.0f, 0.0f, 0.0f);
        end_conditional();
        begin_conditional(queries[1], mode);
        quad(0.1f, -0.5f, 0.9f, 0.5f, 0.0f, 0.0f, 1.0f, 0.0f);
        end_conditional();
        proc<void (APIENTRY *)()>("glFinish")();
        const auto read = proc<void (APIENTRY *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)>("glReadPixels");
        read(side / 4, side / 2, 1, 1, gl_rgba, gl_unsigned_byte, left);
        read(side * 3 / 4, side / 2, 1, 1, gl_rgba, gl_unsigned_byte, right);
        static_cast<void>(inverted_expected);
        return proc<GLenum (APIENTRY *)()>("glGetError")() == 0u;
    }

private:
    FakeOpengl32 &gl_;
};

}

TEST(fullstack_opengl_icd, conditional_render_draws_what_the_query_result_and_the_mode_say_on_the_host_gpu)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    ConditionalRenderReplay replay(gl);
    CHECK(replay.prepare());
    constexpr GLenum samples_passed = 0x8914u, any_samples_passed = 0x8C2Fu;
    constexpr GLenum modes[] = {0x8E13u, 0x8E14u, 0x8E15u, 0x8E16u, 0x8E17u, 0x8E18u, 0x8E19u, 0x8E1Au};
    std::uint32_t wrong = 0u;
    for (const GLenum type : {samples_passed, any_samples_passed}) {
      for (const GLenum mode : modes) {
        const bool inverted = mode >= 0x8E17u;
        std::uint8_t left[4] = {}, right[4] = {};
        CHECK(replay.run(type, mode, inverted, left, right));
        const bool left_drawn = left[0] == 255u && left[1] == 0u;
        const bool right_drawn = right[1] == 255u && right[0] == 0u;
        const bool left_expected = !inverted;
        const bool right_expected = inverted;
        if (left_drawn != left_expected || right_drawn != right_expected) {
          wrong++;
          std::fprintf(stderr, "conditional render type 0x%x mode 0x%x: left %02x%02x%02x right %02x%02x%02x\n",
                       static_cast<unsigned>(type), static_cast<unsigned>(mode), left[0], left[1], left[2],
                       right[0], right[1], right[2]);
        }
      }
    }
    CHECK_EQ(wrong, 0u);
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, a_map_asking_for_access_the_storage_lacks_is_refused_where_the_buffer_was_made_and_where_it_is_shared)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const first = gl.create_context(process.dc());
    void *const second = gl.create_context(process.dc());
    CHECK(first != nullptr && second != nullptr);
    CHECK(gl.share_lists(first, second));
    CHECK(gl.make_current(process.dc(), first));
    using GenBuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using DeleteBuffers = void (APIENTRY *)(GLsizei, const GLuint *);
    using BindBuffer = void (APIENTRY *)(GLenum, GLuint);
    using BufferData = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLenum);
    using BufferStorage = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLbitfield);
    using MapBufferRange = void *(APIENTRY *)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using UnmapBuffer = GLboolean (APIENTRY *)(GLenum);
    using GetBufferParameteriv = void (APIENTRY *)(GLenum, GLenum, GLint *);
    const auto gen = reinterpret_cast<GenBuffers>(gl.get_proc_address("glGenBuffers"));
    const auto drop = reinterpret_cast<DeleteBuffers>(gl.get_proc_address("glDeleteBuffers"));
    const auto bind = reinterpret_cast<BindBuffer>(gl.get_proc_address("glBindBuffer"));
    const auto data = reinterpret_cast<BufferData>(gl.get_proc_address("glBufferData"));
    const auto storage = reinterpret_cast<BufferStorage>(gl.get_proc_address("glBufferStorage"));
    const auto map = reinterpret_cast<MapBufferRange>(gl.get_proc_address("glMapBufferRange"));
    const auto unmap = reinterpret_cast<UnmapBuffer>(gl.get_proc_address("glUnmapBuffer"));
    const auto parameter = reinterpret_cast<GetBufferParameteriv>(gl.get_proc_address("glGetBufferParameteriv"));
    const auto error = gl.gl<GLenum (APIENTRY *)()>(slot_get_error);
    constexpr GLenum     array_buffer = 0x8892u, static_draw = 0x88E4u, storage_flags = 0x8220u,
                         invalid_operation = 0x0502u;
    constexpr GLbitfield map_read = 0x0001u, map_write = 0x0002u, persistent = 0x0040u;
    std::uint8_t bytes[64];
    for (std::uint32_t at = 0u; at < sizeof bytes; at++) bytes[at] = static_cast<std::uint8_t>(at * 3u + 1u);
    GLuint buffers[2] = {};
    gen(2, buffers);
    bind(array_buffer, buffers[0]);
    data(array_buffer, sizeof bytes, bytes, static_draw);
    bind(array_buffer, buffers[1]);
    storage(array_buffer, sizeof bytes, bytes, map_write);
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK_EQ(error(), 0u);
    void *const contexts[] = {first, second};
    for (void *const context : contexts) {
      CHECK(gl.make_current(process.dc(), context));
      bind(array_buffer, buffers[0]);
      CHECK(map(array_buffer, 0, sizeof bytes, map_write | persistent) == nullptr);
      CHECK_EQ(error(), invalid_operation);
      const auto *const read = static_cast<const std::uint8_t *>(map(array_buffer, 0, sizeof bytes, map_read));
      CHECK(read != nullptr && std::memcmp(read, bytes, sizeof bytes) == 0);
      CHECK(unmap(array_buffer) == 1u);
      bind(array_buffer, buffers[1]);
      CHECK(map(array_buffer, 0, sizeof bytes, map_read) == nullptr);
      CHECK_EQ(error(), invalid_operation);
      CHECK(map(array_buffer, 0, sizeof bytes, map_write) != nullptr);
      CHECK(unmap(array_buffer) == 1u);
      GLint flags = 0;
      parameter(array_buffer, storage_flags, &flags);
      CHECK_EQ(static_cast<GLbitfield>(flags) & (map_read | map_write | persistent), map_write);
      CHECK_EQ(error(), 0u);
    }
    drop(2, buffers);
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK_EQ(error(), 0u);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(second));
    CHECK(gl.delete_context(first)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

namespace {

// Each context of a share group refuses a sub-data into storage made without GL_DYNAMIC_STORAGE_BIT: the one that made
// the storage by what it holds, a sharer by the host's verdict, which the executor records and the sharer's glGetError
// reads from the counts the arena publishes or, without an arena, from the host's answer to glGetError.
void refuses_sub_data_in_every_sharing_context(FullStackRig &rig, const char *arena_shown)
{
    GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const first = gl.create_context(process.dc());
    void *const second = gl.create_context(process.dc());
    CHECK(first != nullptr && second != nullptr);
    CHECK(gl.share_lists(first, second));
    CHECK(gl.make_current(process.dc(), first));
    using GenBuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using DeleteBuffers = void (APIENTRY *)(GLsizei, const GLuint *);
    using BindBuffer = void (APIENTRY *)(GLenum, GLuint);
    using BufferStorage = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLbitfield);
    using BufferSubData = void (APIENTRY *)(GLenum, GLintptr, GLsizeiptr, const void *);
    using NamedBufferSubData = void (APIENTRY *)(GLuint, GLintptr, GLsizeiptr, const void *);
    using GetBufferSubData = void (APIENTRY *)(GLenum, GLintptr, GLsizeiptr, void *);
    using MapBufferRange = void *(APIENTRY *)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using UnmapBuffer = GLboolean (APIENTRY *)(GLenum);
    const auto gen = reinterpret_cast<GenBuffers>(gl.get_proc_address("glGenBuffers"));
    const auto drop = reinterpret_cast<DeleteBuffers>(gl.get_proc_address("glDeleteBuffers"));
    const auto bind = reinterpret_cast<BindBuffer>(gl.get_proc_address("glBindBuffer"));
    const auto storage = reinterpret_cast<BufferStorage>(gl.get_proc_address("glBufferStorage"));
    const auto sub_data = reinterpret_cast<BufferSubData>(gl.get_proc_address("glBufferSubData"));
    const auto named_sub_data = reinterpret_cast<NamedBufferSubData>(gl.get_proc_address("glNamedBufferSubData"));
    const auto read_back = reinterpret_cast<GetBufferSubData>(gl.get_proc_address("glGetBufferSubData"));
    const auto map = reinterpret_cast<MapBufferRange>(gl.get_proc_address("glMapBufferRange"));
    const auto unmap = reinterpret_cast<UnmapBuffer>(gl.get_proc_address("glUnmapBuffer"));
    const auto error = gl.gl<GLenum (APIENTRY *)()>(slot_get_error);
    constexpr GLenum     array_buffer = 0x8892u, invalid_operation = 0x0502u;
    constexpr GLbitfield map_write = 0x0002u, dynamic_storage = 0x0100u;
    std::uint8_t made[64];
    std::uint8_t written[64];
    std::uint8_t mapped[64];
    for (std::uint32_t at = 0u; at < sizeof made; at++) {
      made[at] = static_cast<std::uint8_t>(at * 3u + 1u);
      written[at] = static_cast<std::uint8_t>(at * 5u + 2u);
      mapped[at] = static_cast<std::uint8_t>(at * 7u + 3u);
    }
    GLuint buffers[2] = {};
    gen(2, buffers);
    bind(array_buffer, buffers[0]);
    storage(array_buffer, sizeof made, made, map_write);
    bind(array_buffer, buffers[1]);
    storage(array_buffer, sizeof made, made, map_write | dynamic_storage);
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK_EQ(error(), 0u);
    std::uint8_t held[64] = {};
    void *const contexts[] = {first, second};
    for (void *const context : contexts) {
      CHECK(gl.make_current(process.dc(), context));
      bind(array_buffer, buffers[0]);
      sub_data(array_buffer, 0, sizeof written, written);
      CHECK_EQ(error(), invalid_operation);
      named_sub_data(buffers[0], 16, 16, written);
      CHECK_EQ(error(), invalid_operation);
      read_back(array_buffer, 0, sizeof held, held);
      CHECK_EQ(error(), 0u);
      CHECK(std::memcmp(held, made, sizeof held) == 0);
    }
    bind(array_buffer, buffers[1]);
    sub_data(array_buffer, 0, sizeof written, written);
    CHECK_EQ(error(), 0u);
    read_back(array_buffer, 0, sizeof held, held);
    CHECK(std::memcmp(held, written, sizeof held) == 0);
    bind(array_buffer, buffers[0]);
    auto *const view = static_cast<std::uint8_t *>(map(array_buffer, 0, sizeof mapped, map_write));
    CHECK(view != nullptr);
    if (view != nullptr) std::memcpy(view, mapped, sizeof mapped);
    CHECK(unmap(array_buffer) == 1u);
    CHECK_EQ(error(), 0u);
    CHECK(gl.make_current(process.dc(), first));
    bind(array_buffer, buffers[0]);
    read_back(array_buffer, 0, sizeof held, held);
    CHECK_EQ(error(), 0u);
    CHECK(std::memcmp(held, mapped, sizeof held) == 0);
    drop(2, buffers);
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK_EQ(error(), 0u);
    char            dump[4096] = {};
    av::StateWriter writer(dump, sizeof dump);
    process.root().report(writer);
    CHECK(std::strstr(writer.dump(), arena_shown) != nullptr);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(second));
    CHECK(gl.delete_context(first));
}

}

TEST(fullstack_opengl_icd, a_sub_data_into_storage_made_without_dynamic_storage_is_refused_in_every_context_that_shares_it)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  refuses_sub_data_in_every_sharing_context(rig, " arena=true ");
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, without_an_arena_the_host_s_refusal_of_a_sharer_s_sub_data_reaches_its_glGetError)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  rig.kmt().refuse_host_windows();
  CHECK_EQ(rig.started(), 0);
  refuses_sub_data_in_every_sharing_context(rig, " arena=false ");
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, a_store_whose_data_crosses_in_pieces_leaves_the_old_store_whole_when_the_gl_refuses_it)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const maker = gl.create_context(process.dc());
    void *const sharers[3] = {gl.create_context(process.dc()), gl.create_context(process.dc()),
                              gl.create_context(process.dc())};
    CHECK(maker != nullptr);
    // Each sharer's host context is made while the maker lives, so the share group outlives the maker.
    for (void *const sharer : sharers) {
      CHECK(sharer != nullptr && gl.share_lists(maker, sharer));
      CHECK(gl.make_current(process.dc(), sharer));
    }
    CHECK(gl.make_current(process.dc(), maker));
    using GenBuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using DeleteBuffers = void (APIENTRY *)(GLsizei, const GLuint *);
    using BindBuffer = void (APIENTRY *)(GLenum, GLuint);
    using BufferStorage = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLbitfield);
    using NamedBufferStorage = void (APIENTRY *)(GLuint, GLsizeiptr, const void *, GLbitfield);
    using BufferData = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLenum);
    using GetBufferSubData = void (APIENTRY *)(GLenum, GLintptr, GLsizeiptr, void *);
    const auto gen = reinterpret_cast<GenBuffers>(gl.get_proc_address("glGenBuffers"));
    const auto drop = reinterpret_cast<DeleteBuffers>(gl.get_proc_address("glDeleteBuffers"));
    const auto bind = reinterpret_cast<BindBuffer>(gl.get_proc_address("glBindBuffer"));
    const auto storage = reinterpret_cast<BufferStorage>(gl.get_proc_address("glBufferStorage"));
    const auto named_storage = reinterpret_cast<NamedBufferStorage>(gl.get_proc_address("glNamedBufferStorage"));
    const auto data = reinterpret_cast<BufferData>(gl.get_proc_address("glBufferData"));
    const auto read_back = reinterpret_cast<GetBufferSubData>(gl.get_proc_address("glGetBufferSubData"));
    const auto error = gl.gl<GLenum (APIENTRY *)()>(slot_get_error);
    const auto finish = gl.gl<void (APIENTRY *)()>(slot_finish);
    constexpr GLenum     array_buffer = 0x8892u, static_draw = 0x88E4u, invalid_operation = 0x0502u;
    constexpr GLbitfield map_write = 0x0002u;
    // Past the arena, so the data of each store crosses in pieces after its call; a context that holds nothing of the
    // buffer, where no other live context does either, sends them without waiting for the verdict.
    constexpr std::size_t bytes = (std::size_t{33} << 20u) + 5u;
    static std::uint8_t made[bytes];
    static std::uint8_t other[bytes];
    static std::uint8_t held[bytes];
    for (std::size_t at = 0u; at < bytes; at++) {
      made[at] = static_cast<std::uint8_t>(at * 3u + at / 4093u);
      other[at] = static_cast<std::uint8_t>(at * 7u + 1u);
    }
    GLuint buffers[2] = {};
    gen(2, buffers);
    bind(array_buffer, buffers[0]);
    storage(array_buffer, bytes, made, map_write);
    finish();
    CHECK_EQ(error(), 0u);
    void *leaving = maker;
    for (std::uint32_t way = 0u; way < 3u; way++) {
      CHECK(gl.make_current(process.dc(), sharers[way]));
      CHECK(gl.delete_context(leaving));
      leaving = sharers[way];
      bind(array_buffer, buffers[0]);
      if (way == 0u) storage(array_buffer, bytes, other, map_write);
      if (way == 1u) data(array_buffer, bytes, other, static_draw);
      if (way == 2u) named_storage(buffers[0], bytes, other, map_write);
      CHECK_EQ(error(), invalid_operation);
      std::memset(held, 0xEE, sizeof held);
      read_back(array_buffer, 0, bytes, held);
      CHECK_EQ(error(), 0u);
      CHECK(std::memcmp(held, made, bytes) == 0);
    }
    bind(array_buffer, buffers[1]);
    data(array_buffer, bytes, other, static_draw);
    CHECK_EQ(error(), 0u);
    read_back(array_buffer, 0, bytes, held);
    CHECK(std::memcmp(held, other, bytes) == 0);
    drop(2, buffers);
    finish();
    CHECK_EQ(error(), 0u);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(leaving)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, a_buffer_reports_and_maps_by_the_storage_the_application_made_in_every_context_that_shares_it)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const av::LentBlockAnswer &lent = lent_block();
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const first = gl.create_context(process.dc());
    void *const second = gl.create_context(process.dc());
    CHECK(first != nullptr && second != nullptr);
    CHECK(gl.share_lists(first, second));
    CHECK(gl.make_current(process.dc(), first));
    using GenBuffers = void (APIENTRY *)(GLsizei, GLuint *);
    using DeleteBuffers = void (APIENTRY *)(GLsizei, const GLuint *);
    using BindBuffer = void (APIENTRY *)(GLenum, GLuint);
    using BufferData = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLenum);
    using BufferStorage = void (APIENTRY *)(GLenum, GLsizeiptr, const void *, GLbitfield);
    using MapBufferRange = void *(APIENTRY *)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using UnmapBuffer = GLboolean (APIENTRY *)(GLenum);
    using GetBufferParameteriv = void (APIENTRY *)(GLenum, GLenum, GLint *);
    const auto gen = reinterpret_cast<GenBuffers>(gl.get_proc_address("glGenBuffers"));
    const auto drop = reinterpret_cast<DeleteBuffers>(gl.get_proc_address("glDeleteBuffers"));
    const auto bind = reinterpret_cast<BindBuffer>(gl.get_proc_address("glBindBuffer"));
    const auto data = reinterpret_cast<BufferData>(gl.get_proc_address("glBufferData"));
    const auto storage = reinterpret_cast<BufferStorage>(gl.get_proc_address("glBufferStorage"));
    const auto map = reinterpret_cast<MapBufferRange>(gl.get_proc_address("glMapBufferRange"));
    const auto unmap = reinterpret_cast<UnmapBuffer>(gl.get_proc_address("glUnmapBuffer"));
    const auto parameter = reinterpret_cast<GetBufferParameteriv>(gl.get_proc_address("glGetBufferParameteriv"));
    const auto error = gl.gl<GLenum (APIENTRY *)()>(slot_get_error);
    constexpr GLenum     array_buffer = 0x8892u, pinned_target = 0x9160u, static_draw = 0x88E4u,
                         storage_flags = 0x8220u, invalid_operation = 0x0502u;
    constexpr GLbitfield map_read = 0x0001u, map_write = 0x0002u, data_flags = 0x0103u;
    constexpr GLsizeiptr pinned_bytes = 4096;
    alignas(4096) static std::uint8_t pages[pinned_bytes];
    for (GLsizeiptr at = 0; at < pinned_bytes; at++) pages[at] = static_cast<std::uint8_t>(at * 7 + 3);
    std::uint8_t bytes[64];
    for (std::uint32_t at = 0u; at < sizeof bytes; at++) bytes[at] = static_cast<std::uint8_t>(at * 3u + 1u);
    GLuint buffers[2] = {};
    gen(2, buffers);
    bind(array_buffer, buffers[0]);
    storage(array_buffer, sizeof bytes, bytes, map_write);
    bind(pinned_target, buffers[1]);
    data(pinned_target, pinned_bytes, pages, static_draw);
    const GLenum pinned = error();
    const bool   pins = pinned == 0u;
    if (!pins) CHECK_EQ(pinned, invalid_operation);
    std::fprintf(stderr, "the host GL %s a lent block: pinned memory %s\n",
                 !lent.asked() ? "was not asked about" : lent.taken() ? "takes" : "refuses", pins ? "judged" : "refused");
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK_EQ(error(), 0u);
    void *const contexts[] = {first, second};
    for (void *const context : contexts) {
      CHECK(gl.make_current(process.dc(), context));
      bind(array_buffer, buffers[0]);
      GLint flags = 0;
      parameter(array_buffer, storage_flags, &flags);
      CHECK_EQ(static_cast<GLbitfield>(flags), map_write);
      CHECK(map(array_buffer, 0, sizeof bytes, map_read) == nullptr);
      CHECK_EQ(error(), invalid_operation);
      if (!pins) continue;
      bind(array_buffer, buffers[1]);
      parameter(array_buffer, storage_flags, &flags);
      CHECK_EQ(static_cast<GLbitfield>(flags), data_flags);
      const auto *const read = static_cast<const std::uint8_t *>(map(array_buffer, 0, pinned_bytes, map_read));
      CHECK(read != nullptr && std::memcmp(read, pages, pinned_bytes) == 0);
      CHECK(unmap(array_buffer) == 1u);
      CHECK_EQ(error(), 0u);
    }
    drop(2, buffers);
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK_EQ(error(), 0u);
    CHECK(process.root().invariants_hold());
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(second));
    CHECK(gl.delete_context(first)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }

TEST(fullstack_opengl_icd, a_process_that_follows_one_whose_host_gl_raised_an_error_reads_none_of_that_error)
{ const WidestHostGpu &gpu = widest_gpu();
  if ((gpu.sub_apis() & AV_EXECUTOR_SUB_API_OPENGL) == 0u) return;
  const ExecutorLibraryFile &library = shared_library();
  CHECK(library.ops() != nullptr);
  if (library.ops() == nullptr) return;
  FullStackRig rig(*library.ops(), gpu.uuid());
  rig.kmt().let_process_watch();
  CHECK_EQ(rig.started(), 0);
  constexpr GLenum invalid_enum = 0x0500u, no_such_hint = 0x7FFFu, nicest = 0x1102u;
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    gl.gl<void (APIENTRY *)(GLenum, GLenum)>(slot_hint)(no_such_hint, nicest);
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), invalid_enum);
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context)); }
  CHECK_EQ(rig.device().device().contexts(), 0u);
  { GlProcess process(rig.kmt());
    FakeOpengl32 &gl = process.opengl32();
    CHECK(gl.load(GlIcdRoot::icd_version, 1u) == FakeOpengl32::Load::loaded);
    CHECK(gl.set_pixel_format(process.dc(), 1));
    void *const context = gl.create_context(process.dc());
    CHECK(context != nullptr);
    CHECK(gl.make_current(process.dc(), context));
    gl.gl<void (APIENTRY *)()>(slot_finish)();
    CHECK_EQ(gl.gl<GLenum (APIENTRY *)()>(slot_get_error)(), 0u);
    CHECK(gl.make_current(nullptr, nullptr));
    CHECK(gl.delete_context(context)); }
  CHECK_EQ(rig.kmt().open_objects(), 0u);
  CHECK_EQ(rig.device().device().contexts(), 0u); }
