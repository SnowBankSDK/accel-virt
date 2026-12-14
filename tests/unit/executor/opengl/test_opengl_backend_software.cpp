#include "core/support/object_storage.hpp"
#include "executor/monotonic_clock.hpp"
#include "harness/executor/software_gl.hpp"
#include "executor/opengl/gl_memory_group.hpp"
#include "executor/teardown_budget.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/generous_budget.hpp"
#include "harness/executor/payload_of.hpp"
#include "harness/executor/lent_pages.hpp"
#include "executor/opengl/gl_pinned_pages.hpp"
#include "core/log/driver_log.hpp"
#include "device/abi/av_executor.h"
#include "executor/executor_log.hpp"
#include "executor/host_lifecycle_gate.hpp"
#include "executor/opengl/opengl_backend.hpp"
#include "executor/exported_memory.hpp"
#include "executor/source_memory.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/shim/gl_display.hpp"
#include "executor/shim/gl_host_import.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"
#include "proto/generated/glmem/glmem_protocol_ids.h"
#include "proto/generated/opengl/gl_protocol_ids.h"
#include "proto/submission/blob_role.hpp"
#include "proto/submission/gl_error_word.hpp"
#include "proto/submission/published_slot_layout.hpp"
#include "proto/wire/wire_arena.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <linux/udmabuf.h>

namespace av {
struct OpenGlBackendProbe {
    static const glproto::RealGl &gl(OpenGlBackend &backend)
    {
        CHECK(backend.context_.make_current());
        return backend.gl_;
    }
    static glproto::RealGl &writable(OpenGlBackend &backend)
    {
        CHECK(backend.context_.make_current());
        return backend.gl_;
    }
    static GlMemoryObjects &memories(OpenGlBackend &backend) { return backend.memories_; }
    static GlDmaBufImages  &images(OpenGlBackend &backend) { return backend.images_; }
    static uint8_t          errors(OpenGlBackend &backend, uint32_t kind) { return backend.errors_.count(kind); }
    static GlHostImport    &import(OpenGlBackend &backend) { return backend.import_; }
    static GlPrivateBuffers &privates(OpenGlBackend &backend) { return backend.privates_; }
};

struct GlHostImportProbe {
    using ImportFd = void(APIENTRY *)(GLuint, GLuint64, GLenum, GLint);

    static ImportFd      real;
    static std::uint32_t asked;

    static void with_a_bad_handle_type(GLuint memory, GLuint64 size, GLenum, GLint fd) { real(memory, size, 0u, fd); }
    static void counted(GLuint memory, GLuint64 size, GLenum type, GLint fd)
    {
        asked++;
        real(memory, size, type, fd);
    }

    // Every memory object import still reaches the host GL, and is counted on its way.
    static void count_memory(GlHostImport &import)
    {
        CHECK(import.import_memory_fd_ != nullptr);
        asked = 0u;
        real = import.import_memory_fd_;
        import.import_memory_fd_ = counted;
    }

    // The host GL refuses every memory object import, with the error a real refusal leaves.
    static void refuse_memory(GlHostImport &import)
    {
        CHECK(import.import_memory_fd_ != nullptr);
        real = import.import_memory_fd_;
        import.import_memory_fd_ = with_a_bad_handle_type;
    }
};

GlHostImportProbe::ImportFd GlHostImportProbe::real = nullptr;
std::uint32_t               GlHostImportProbe::asked = 0u;
}

using av::GlHostImportProbe;
using av::OpenGlBackend;
using av::OpenGlBackendProbe;

namespace {

av::SoftwareGl &software()
{
    static av::ObjectStorage<av::SoftwareGl> display;
    static const av::Status made = display.construct();
    static_cast<void>(made);
    return display.object();
}

struct SoftwareOnly {
    SoftwareOnly()
    {
        setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
        setenv("MESA_LOADER_DRIVER_OVERRIDE", "swrast", 1);
        setenv("GALLIUM_DRIVER", "llvmpipe", 1);
        setenv("__EGL_VENDOR_LIBRARY_FILENAMES", "/usr/share/glvnd/egl_vendor.d/50_mesa.json", 1);
        setenv("VK_DRIVER_FILES", "/nonexistent", 1);
        setenv("VK_ICD_FILENAMES", "/nonexistent", 1);
        setenv("OCL_ICD_VENDORS", "/nonexistent", 1);
    }
};

const SoftwareOnly software_only;

constexpr unsigned gl_renderer = 0x1F01u;
constexpr unsigned gl_texture_2d = 0x0DE1u;
constexpr unsigned gl_rgba8 = 0x8058u;
constexpr unsigned gl_srgb8_alpha8 = 0x8C43u;
constexpr unsigned gl_rgb565 = 0x8D62u;
constexpr unsigned gl_rgba = 0x1908u;
constexpr unsigned gl_unsigned_byte = 0x1401u;
constexpr unsigned gl_color_buffer_bit = 0x4000u;
constexpr unsigned gl_texture_internal_format = 0x1003u;
constexpr unsigned gl_texture_width = 0x1000u;
constexpr unsigned dxgi_r8g8b8a8_unorm = 28u;
constexpr std::uint64_t memory_bytes = 1u << 20u;
constexpr std::uint32_t side = 64u;
constexpr std::uint32_t row_bytes = side * 4u;
constexpr std::uint32_t iterations = 256u;
constexpr std::uint32_t threads = 8u;

using GetString = const unsigned char *(*)(unsigned);
using IsMemoryObject = unsigned char (*)(unsigned);
using StorageTwoD = void (*)(unsigned, int, unsigned, int, int);
using GetTextureImage = void (*)(unsigned, int, unsigned, unsigned, int, void *);
using GetTextureLevel = void (*)(unsigned, int, unsigned, int *);

av::RecordingLog sink;
av::ExecutorLog  executor_log(sink);

class Command {
public:
    explicit Command(std::uint32_t id) : id_(id), bytes_{}, writer_(bytes_, sizeof bytes_) {}

    Command &varint(std::uint64_t value)
    {
        writer_.write_varint(value);
        return *this;
    }
    Command &pod8(std::uint8_t value)
    {
        writer_.write_pod<std::uint8_t>(value);
        return *this;
    }
    Command &pod32(std::uint32_t value)
    {
        writer_.write_pod<std::uint32_t>(value);
        return *this;
    }
    Command &pod64(std::uint64_t value)
    {
        writer_.write_pod<std::uint64_t>(value);
        return *this;
    }

    bool run(OpenGlBackend &backend) const
    {
        std::uint8_t reply[256];
        std::size_t  replied = 0u;
        return run(backend, reply, sizeof reply, replied);
    }

    bool run_unanswered(OpenGlBackend &backend) const
    {
        std::uint8_t   block[4096];
        av::WireArena  arena(block, sizeof block);
        av::WireReader payload(bytes_, writer_.offset());
        av::WireWriter answer(nullptr, 0u);
        return backend.run(id_, payload, answer, arena);
    }

    bool run(OpenGlBackend &backend, std::uint8_t *reply, std::size_t room, std::size_t &replied) const
    {
        std::uint8_t   block[4096];
        av::WireArena  arena(block, sizeof block);
        av::WireReader payload(bytes_, writer_.offset());
        av::WireWriter answer(reply, room);
        const bool     ran = backend.run(id_, payload, answer, arena);
        replied = answer.offset();
        return ran;
    }

private:
    std::uint32_t  id_;
    std::uint8_t   bytes_[256];
    av::WireWriter writer_;
};

bool store_in_memory(OpenGlBackend &backend, unsigned texture, std::uint32_t width, std::uint32_t height,
                     std::uint64_t memory, std::uint64_t offset, unsigned format)
{
    return Command(av::glproto::kCmd_glTextureStorageMem2DEXT)
        .varint(texture)
        .varint(1u)
        .varint(format)
        .varint(width)
        .varint(height)
        .varint(memory)
        .varint(offset)
        .run(backend);
}

bool store_in_memory(OpenGlBackend &backend, unsigned texture, std::uint32_t edge, std::uint64_t memory,
                     std::uint64_t offset, unsigned format = gl_rgba8)
{
    return store_in_memory(backend, texture, edge, edge, memory, offset, format);
}

bool fence_sync(OpenGlBackend &backend, std::uint64_t token)
{
    constexpr unsigned gl_sync_gpu_commands_complete = 0x9117u;
    return Command(av::glproto::kCmd_glFenceSync).pod64(token).varint(gl_sync_gpu_commands_complete).varint(0u).run(backend);
}

bool delete_texture(OpenGlBackend &backend, unsigned texture)
{
    return Command(av::glproto::kCmd_glDeleteTextures).varint(1u).pod8(1u).varint(4u).pod32(texture).run(backend);
}

unsigned make_texture(OpenGlBackend &backend)
{
    std::uint8_t reply[32];
    std::size_t  replied = 0u;
    if (!Command(av::glproto::kCmd_glCreateTextures)
             .varint(gl_texture_2d)
             .varint(1u)
             .pod8(1u)
             .varint(sizeof(unsigned))
             .run(backend, reply, sizeof reply, replied))
        return 0u;
    av::WireReader answer(reply, replied);
    std::uint64_t  bytes = 0u;
    unsigned       texture = 0u;
    return answer.read_varint(bytes) && bytes == sizeof texture && answer.read(&texture, sizeof texture) ? texture : 0u;
}

StorageTwoD plain_storage = nullptr;
unsigned    stub_calls = 0u;

void storage_from_memory_as_plain(GLuint texture, GLsizei levels, GLenum format, GLsizei width, GLsizei height,
                                  GLuint, GLuint64)
{
    __atomic_fetch_add(&stub_calls, 1u, __ATOMIC_RELAXED);
    __atomic_load_n(&plain_storage, __ATOMIC_RELAXED)(texture, levels, format, width, height);
}

void use_plain_storage(OpenGlBackend &backend)
{
    __atomic_store_n(&plain_storage, reinterpret_cast<StorageTwoD>(eglGetProcAddress("glTextureStorage2D")),
                     __ATOMIC_RELAXED);
    __atomic_store_n(&stub_calls, 0u, __ATOMIC_RELAXED);
    OpenGlBackendProbe::writable(backend).glTextureStorageMem2DEXT = storage_from_memory_as_plain;
}

bool memory_object_exists(unsigned name)
{
    auto *const is_object = reinterpret_cast<IsMemoryObject>(eglGetProcAddress("glIsMemoryObjectEXT"));
    return is_object != nullptr && is_object(name) != 0;
}

class Memfd {
public:
    explicit Memfd(std::uint64_t bytes) : fd_(memfd_create("av-software", MFD_CLOEXEC))
    {
        if (fd_ >= 0 && ftruncate(fd_, static_cast<off_t>(bytes)) != 0) {
            close(fd_);
            fd_ = -1;
        }
    }
    ~Memfd()
    {
        if (fd_ >= 0) close(fd_);
    }
    Memfd(const Memfd &) = delete;
    Memfd &operator=(const Memfd &) = delete;

    int fd() const { return fd_; }

private:
    int fd_;
};

bool import_memory(OpenGlBackend &backend, int fd, std::uint64_t claimed, const av::SharedImageShape &shape,
                   std::uint64_t &name, std::uint64_t &detail)
{
    return backend.import_object(AV_SHARED_MEMORY, av::PayloadOf(AV_SHARED_HANDLE_DMA_BUF, fd), claimed, shape, 0u, name,
                                 detail);
}

bool skipped()
{
    if (software().usable()) return false;
    std::fprintf(stderr, "no llvmpipe EGL device: software GL tests skipped\n");
    return true;
}

// llvmpipe from Mesa 26.3 imports as a memory object only memory it exported itself, so a memfd or a
// dma-buf made here is refused, and the tests of the memory object path have nothing to run on.
bool foreign_memory_refused()
{
    static const bool refused = [] {
        OpenGlBackend backend(executor_log.opengl());
        if (!backend.initialize(software().display(), nullptr, nullptr)) return true;
        Memfd         memfd(memory_bytes);
        std::uint64_t name = 0u, detail = 0u;
        const bool imported = import_memory(backend, memfd.fd(), memory_bytes, av::SharedImageShape(), name, detail);
        if (imported) backend.release_object(AV_SHARED_MEMORY, name, detail);
        backend.shut_down();
        return !imported;
    }();
    if (refused) std::fprintf(stderr, "this llvmpipe imports no memory it did not export: memory object test skipped\n");
    return refused;
}

}

TEST(opengl_backend_software, the_display_under_test_is_llvmpipe_and_nothing_else)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  auto *const get_string = reinterpret_cast<GetString>(eglGetProcAddress("glGetString"));
  OpenGlBackendProbe::gl(backend);
  const char *const renderer = reinterpret_cast<const char *>(get_string(gl_renderer));
  CHECK(renderer != nullptr && std::strstr(renderer, "llvmpipe") != nullptr);
  backend.shut_down(); }

TEST(opengl_backend_software, drain_on_a_backend_that_never_opened_returns_and_has_nothing_in_flight)
{ OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.drain(av::GenerousBudget().budget()));
  std::uint64_t marked = 7u, reached = 7u;
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 0u);
  CHECK_EQ(reached, 0u); }

TEST(opengl_backend_software, drain_finishes_the_work_and_brings_the_reached_mark_up_to_the_marked_one)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  const av::glproto::RealGl &gl = OpenGlBackendProbe::gl(backend);
  CHECK(Command(av::glproto::kCmd_glFlush).run(backend));
  gl.glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
  gl.glClear(gl_color_buffer_bit);
  backend.end_batch();
  std::uint64_t marked = 0u, reached = 0u;
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 1u);
  CHECK(backend.drain(av::GenerousBudget().budget()));
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 1u);
  CHECK_EQ(reached, 1u);
  backend.shut_down(); }

TEST(opengl_backend_software, no_fence_is_made_while_an_occlusion_query_is_open_and_the_owed_one_follows_its_end)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  const av::glproto::RealGl &gl = OpenGlBackendProbe::gl(backend);
  constexpr std::uint64_t samples_passed = 0x8914u;
  GLuint query = 0u;
  gl.glGenQueries(1, &query);
  CHECK(Command(av::glproto::kCmd_glBeginQuery).varint(samples_passed).varint(query).run(backend));
  backend.end_batch();
  std::uint64_t marked = 0u, reached = 0u;
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 0u);
  backend.end_batch();
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 0u);
  CHECK(Command(av::glproto::kCmd_glEndQuery).varint(samples_passed).run(backend));
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 1u);
  backend.end_batch();
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 2u);
  backend.shut_down(); }

TEST(opengl_backend_software, no_fence_is_made_while_advanced_blending_is_enabled_until_something_needs_the_gpu)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  CHECK(Command(av::glproto::kCmd_glBlendEquation).varint(0x9294u).run(backend));
  CHECK(Command(av::glproto::kCmd_glEnable).varint(0x0BE2u).run(backend));
  std::uint64_t marked = 0u, reached = 0u;
  backend.end_batch();
  backend.end_batch();
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 0u);
  CHECK(Command(av::glproto::kCmd_glFlush).run(backend));
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 1u);
  backend.end_batch();
  CHECK(Command(av::glproto::kCmd_glDisable).varint(0x0BE2u).run(backend));
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 2u);
  backend.end_batch();
  backend.gpu_progress(marked, reached);
  CHECK_EQ(marked, 3u);
  backend.shut_down(); }

namespace {

GLenum (*real_wait)(GLsync, GLbitfield, GLuint64) = nullptr;
unsigned waits = 0u;
GLuint64 waited_nanoseconds = 0u;
GLenum   wait_answer = 0u;

GLenum counted_wait(GLsync sync, GLbitfield flags, GLuint64 nanoseconds)
{
    waits++;
    waited_nanoseconds = nanoseconds;
    const GLenum real = real_wait(sync, flags, nanoseconds);
    return wait_answer != 0u ? wait_answer : real;
}

}

TEST(opengl_backend_software, drain_waits_on_a_fence_for_no_longer_than_its_budget_before_it_settles)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  real_wait = OpenGlBackendProbe::writable(backend).glClientWaitSync;
  waits = 0u;
  wait_answer = 0u;
  OpenGlBackendProbe::writable(backend).glClientWaitSync = counted_wait;
  av::MonotonicClock clock;
  av::TeardownBudget budget(clock, 700u * 1000u * 1000u);
  CHECK(backend.drain(budget));
  CHECK_EQ(waits, 1u);
  CHECK(waited_nanoseconds <= 700u * 1000u * 1000u);
  CHECK(waited_nanoseconds > 0u);
  OpenGlBackendProbe::writable(backend).glClientWaitSync = real_wait;
  backend.shut_down(); }

TEST(opengl_backend_software, a_drain_whose_fence_does_not_signal_in_the_budget_is_reported_unfinished)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  real_wait = OpenGlBackendProbe::writable(backend).glClientWaitSync;
  waits = 0u;
  wait_answer = 0x911Bu;
  OpenGlBackendProbe::writable(backend).glClientWaitSync = counted_wait;
  CHECK(!backend.drain(av::GenerousBudget().budget()));
  wait_answer = 0u;
  CHECK(backend.drain(av::GenerousBudget().budget()));
  OpenGlBackendProbe::writable(backend).glClientWaitSync = real_wait;
  backend.shut_down(); }

TEST(opengl_backend_software, drain_reclaims_a_retired_memory_object_once_the_work_that_named_it_is_done)
{ if (skipped() || foreign_memory_refused()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  Memfd         memfd(memory_bytes);
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(backend, memfd.fd(), memory_bytes, av::SharedImageShape(), name, detail));
  CHECK(name != 0u);
  CHECK(memory_object_exists(static_cast<unsigned>(name)));
  backend.release_object(AV_SHARED_MEMORY, name, detail);
  CHECK(Command(av::glproto::kCmd_glFlush).run(backend));
  backend.end_batch();
  CHECK(backend.drain(av::GenerousBudget().budget()));
  CHECK(!memory_object_exists(static_cast<unsigned>(name)));
  CHECK_EQ(OpenGlBackendProbe::memories(backend).count(), 0u);
  backend.shut_down(); }

TEST(opengl_backend_software, a_texture_placed_on_imported_memory_keeps_the_memory_object_after_the_memory_is_released)
{ if (skipped() || foreign_memory_refused()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  use_plain_storage(backend);
  Memfd         memfd(memory_bytes);
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(backend, memfd.fd(), memory_bytes, av::SharedImageShape(), name, detail));
  const unsigned first = make_texture(backend);
  const unsigned second = make_texture(backend);
  CHECK(store_in_memory(backend, first, side, name, 0u));
  CHECK(store_in_memory(backend, second, side, name, memory_bytes / 2u));
  CHECK_EQ(stub_calls, 2u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).textured(), 2u);
  backend.release_object(AV_SHARED_MEMORY, name, detail);
  backend.end_batch();
  CHECK(backend.drain(av::GenerousBudget().budget()));
  CHECK(memory_object_exists(static_cast<unsigned>(name)));
  CHECK(delete_texture(backend, first));
  backend.end_batch();
  CHECK(backend.drain(av::GenerousBudget().budget()));
  CHECK(memory_object_exists(static_cast<unsigned>(name)));
  CHECK(delete_texture(backend, second));
  CHECK(Command(av::glproto::kCmd_glFlush).run(backend));
  backend.end_batch();
  CHECK(backend.drain(av::GenerousBudget().budget()));
  CHECK(!memory_object_exists(static_cast<unsigned>(name)));
  CHECK_EQ(OpenGlBackendProbe::memories(backend).textured(), 0u);
  backend.shut_down(); }

TEST(opengl_backend_software, a_texture_that_does_not_fit_the_real_size_of_the_memory_is_an_invalid_value)
{ if (skipped() || foreign_memory_refused()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  use_plain_storage(backend);
  Memfd         memfd(side * side * 4u);
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(backend, memfd.fd(), memory_bytes, av::SharedImageShape(), name, detail));
  const unsigned texture = make_texture(backend);
  CHECK(store_in_memory(backend, texture, side * 2u, name, 0u));
  CHECK_EQ(stub_calls, 0u);
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 1u), 1u);
  CHECK(store_in_memory(backend, texture, side, name, 0u));
  CHECK_EQ(stub_calls, 1u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).textured(), 1u);
  backend.shut_down(); }

TEST(opengl_backend_software, an_error_recorded_by_the_decoder_lands_in_the_published_error_word)
{ OpenGlBackend backend(executor_log.opengl());
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 1u), 0u);
  backend.record_error(0x0501u);
  backend.record_error(0x0501u);
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 1u), 2u);
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 2u), 0u); }

TEST(opengl_backend_software, a_session_in_a_backend_another_session_left_publishes_none_of_the_errors_counted_before_it)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  backend.record_error(0x0502u);
  backend.record_error(0x0500u);
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 2u), 1u);
  backend.shut_down();
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 0u), 0u);
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 2u), 0u);
  backend.record_error(0x0502u);
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 2u), 1u);
  backend.shut_down(); }

TEST(opengl_backend_software, the_guest_is_offered_no_program_binary_format_and_no_shader_binary_format_but_spir_v)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  const av::glproto::RealGl &gl = OpenGlBackendProbe::gl(backend);
  constexpr GLenum num_program_formats = 0x87FEu, program_formats = 0x87FFu;
  constexpr GLenum num_shader_formats = 0x8DF9u, shader_formats = 0x8DF8u;
  constexpr GLint  untouched = 0x5A5A;
  GLint            count = -1;
  gl.glGetIntegerv(num_program_formats, &count);
  CHECK_EQ(count, 0);
  GLint64 wide = -1;
  gl.glGetInteger64v(num_program_formats, &wide);
  CHECK_EQ(wide, 0);
  GLfloat real = -1.0f;
  gl.glGetFloatv(num_program_formats, &real);
  CHECK(real == 0.0f);
  GLint listed = untouched;
  gl.glGetIntegerv(program_formats, &listed);
  CHECK_EQ(listed, untouched);
  GLint shaders = -1;
  gl.glGetIntegerv(num_shader_formats, &shaders);
  CHECK(shaders == 0 || shaders == 1);
  GLint format = untouched;
  gl.glGetIntegerv(shader_formats, &format);
  CHECK_EQ(format, shaders == 1 ? 0x9551 : untouched);
  backend.shut_down(); }

TEST(opengl_backend_software, a_guest_client_wait_reaches_the_driver_no_longer_than_the_stock_icd_slices_its_waits)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  CHECK_EQ(OpenGlBackendProbe::gl(backend).av_longest_wait, OpenGlBackend::longest_wait_ns);
  CHECK_EQ(OpenGlBackend::longest_wait_ns, 500000000u);
  backend.shut_down(); }

namespace {

alignas(4096) std::uint8_t control_segment[av::PublishedSlotLayout::control_bytes];

av::GlErrorWord published_errors()
{
    std::uint64_t word = 0u;
    std::memcpy(&word, control_segment + av::PublishedSlotLayout(sizeof control_segment).error_word(), sizeof word);
    return av::GlErrorWord(word);
}

}

TEST(opengl_backend_software, an_error_the_executor_records_is_published_before_the_answer_that_follows_it_leaves)
{ if (skipped()) return;
  std::memset(control_segment, 0, sizeof control_segment);
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  av::SourceMemory control(1u, 0x40u, 0u, 1u, av::ExportedMemory(0x99u, -1, control_segment, sizeof control_segment));
  std::uint64_t handle = 0u;
  CHECK(backend.adopt(control, av::BlobRole(av::BlobRole::Kind::arena_segment, 0u), handle));
  CHECK(Command(av::glproto::kCmd_glGenTextures).varint(static_cast<std::uint32_t>(-1)).pod8(1u).varint(4u).run_unanswered(backend));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 1u), 1u);
  CHECK(!published_errors().published());
  std::uint8_t reply[16] = {};
  std::size_t  replied = 0u;
  CHECK(Command(av::glproto::kCmd_glGetError).run(backend, reply, sizeof reply, replied));
  av::WireReader answer(reply, replied);
  std::uint64_t  counts = 0u;
  CHECK(answer.read_varint(counts));
  CHECK_EQ(counts, published_errors().word());
  CHECK(published_errors().published());
  CHECK_EQ(published_errors().count(1u), 1u);
  CHECK_EQ(published_errors().count(2u), 0u);
  backend.end_batch();
  CHECK_EQ(published_errors().count(1u), 1u);
  backend.unbind_arena(control);
  backend.shut_down(); }

TEST(opengl_backend_software, a_negative_count_reaches_the_gl_error_state_and_the_context_keeps_decoding)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  CHECK(Command(av::glproto::kCmd_glGenTextures).varint(static_cast<std::uint32_t>(-1)).pod8(1u).varint(4u).run(backend));
  CHECK(!backend.lost());
  backend.end_batch();
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 1u), 1u);
  CHECK(Command(av::glproto::kCmd_glGenTextures).varint(1u).pod8(1u).varint(4u).run(backend));
  CHECK(Command(av::glproto::kCmd_glFlush).run(backend));
  backend.shut_down(); }

namespace {

class Udmabuf {
public:
    Udmabuf(std::uint64_t bytes) : memfd_(-1), fd_(-1), bytes_(bytes), mapped_(nullptr)
    {
        const int device = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
        if (device < 0) return;
        memfd_ = memfd_create("av-udmabuf", MFD_ALLOW_SEALING | MFD_CLOEXEC);
        if (memfd_ >= 0 && ftruncate(memfd_, static_cast<off_t>(bytes)) == 0 &&
            fcntl(memfd_, F_ADD_SEALS, F_SEAL_SHRINK) == 0) {
            udmabuf_create create = {};
            create.memfd = static_cast<std::uint32_t>(memfd_);
            create.size = bytes;
            fd_ = ioctl(device, UDMABUF_CREATE, &create);
        }
        close(device);
        if (fd_ >= 0) {
            void *const map = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
            mapped_ = map == MAP_FAILED ? nullptr : static_cast<std::uint32_t *>(map);
        }
    }
    ~Udmabuf()
    {
        if (mapped_ != nullptr) munmap(mapped_, bytes_);
        if (fd_ >= 0) close(fd_);
        if (memfd_ >= 0) close(memfd_);
    }
    Udmabuf(const Udmabuf &) = delete;
    Udmabuf &operator=(const Udmabuf &) = delete;

    bool           made() const { return mapped_ != nullptr; }
    int            fd() const { return fd_; }
    std::uint32_t *pixels() const { return mapped_; }

    void let_go()
    {
        if (mapped_ != nullptr) munmap(mapped_, bytes_);
        if (fd_ >= 0) close(fd_);
        if (memfd_ >= 0) close(memfd_);
        mapped_ = nullptr;
        fd_ = -1;
        memfd_ = -1;
    }

private:
    int            memfd_;
    int            fd_;
    std::uint64_t  bytes_;
    std::uint32_t *mapped_;
};

}

TEST(opengl_backend_software, a_linear_dma_buf_is_placed_under_a_texture_as_an_egl_image_with_its_offset_pitch_and_modifier)
{ if (skipped() || foreign_memory_refused()) return;
  Udmabuf buffer(memory_bytes);
  if (!buffer.made()) {
      std::fprintf(stderr, "no udmabuf device: the EGL image path is not run\n");
      return;
  }
  for (std::uint32_t texel = 0u; texel < side * side; texel++) buffer.pixels()[texel] = 0xFF000000u | (texel * 0x010305u);
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  use_plain_storage(backend);
  std::uint64_t name = 0u, detail = 0u;
  const av::SharedImageShape shape(side, side, dxgi_r8g8b8a8_unorm, row_bytes);
  CHECK(import_memory(backend, buffer.fd(), memory_bytes, shape, name, detail));
  CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 1u);
  const unsigned texture = make_texture(backend);
  CHECK(store_in_memory(backend, texture, side, name, 0u));
  CHECK_EQ(stub_calls, 0u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).textured(), 1u);
  auto *const level = reinterpret_cast<GetTextureLevel>(eglGetProcAddress("glGetTextureLevelParameteriv"));
  int width = 0, format = 0;
  level(texture, 0, gl_texture_width, &width);
  level(texture, 0, gl_texture_internal_format, &format);
  CHECK_EQ(width, side);
  CHECK_EQ(format, gl_rgba8);
  std::uint32_t read[side * side] = {};
  auto *const get_image = reinterpret_cast<GetTextureImage>(eglGetProcAddress("glGetTextureImage"));
  get_image(texture, 0, gl_rgba, gl_unsigned_byte, sizeof read, read);
  CHECK_EQ(std::memcmp(read, buffer.pixels(), sizeof read), 0);
  const unsigned other = make_texture(backend);
  CHECK(store_in_memory(backend, other, side, name, 0u));
  CHECK_EQ(stub_calls, 0u);
  CHECK(store_in_memory(backend, texture, side, name, 0u));
  CHECK_EQ(stub_calls, 1u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).textured(), 2u);
  CHECK(delete_texture(backend, texture));
  CHECK(delete_texture(backend, other));
  backend.release_object(AV_SHARED_MEMORY, name, detail);
  CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 1u);
  backend.end_batch();
  CHECK(backend.drain(av::GenerousBudget().budget()));
  CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 0u);
  backend.shut_down(); }

TEST(opengl_backend_software, an_importer_keeps_the_pixels_of_a_dma_buf_after_the_exporter_has_let_every_descriptor_go)
{ if (skipped()) return;
  Udmabuf buffer(memory_bytes);
  if (!buffer.made()) return;
  std::uint32_t expected[side * side];
  for (std::uint32_t texel = 0u; texel < side * side; texel++) {
      expected[texel] = 0xFF000000u | (texel * 0x020401u);
      buffer.pixels()[texel] = expected[texel];
  }
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(backend, buffer.fd(), memory_bytes, av::SharedImageShape(side, side, dxgi_r8g8b8a8_unorm, row_bytes),
                      name, detail));
  const unsigned texture = make_texture(backend);
  CHECK(store_in_memory(backend, texture, side, name, 0u));
  buffer.let_go();
  std::uint32_t read[side * side] = {};
  auto *const get_image = reinterpret_cast<GetTextureImage>(eglGetProcAddress("glGetTextureImage"));
  get_image(texture, 0, gl_rgba, gl_unsigned_byte, sizeof read, read);
  CHECK_EQ(std::memcmp(read, expected, sizeof read), 0);
  backend.shut_down(); }

TEST(opengl_backend_software, rows_shared_at_an_offset_and_a_wider_pitch_are_read_from_that_offset_at_that_pitch)
{ if (skipped()) return;
  constexpr std::uint32_t offset = 4096u;
  constexpr std::uint32_t pitch = row_bytes * 2u;
  Udmabuf buffer(memory_bytes);
  if (!buffer.made()) return;
  std::uint32_t expected[side * side];
  for (std::uint32_t texel = 0u; texel < memory_bytes / 4u; texel++) buffer.pixels()[texel] = 0xFF00FF00u;
  for (std::uint32_t row = 0u; row < side; row++)
      for (std::uint32_t column = 0u; column < side; column++) {
          expected[row * side + column] = 0xFF000000u | ((row * side + column) * 0x030507u);
          buffer.pixels()[(offset + row * pitch) / 4u + column] = expected[row * side + column];
      }
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(backend, buffer.fd(), memory_bytes,
                      av::SharedImageShape(side, side, dxgi_r8g8b8a8_unorm, pitch, 0u, offset, 0u), name, detail));
  const unsigned texture = make_texture(backend);
  CHECK(store_in_memory(backend, texture, side, name, 0u));
  std::uint32_t read[side * side] = {};
  auto *const get_image = reinterpret_cast<GetTextureImage>(eglGetProcAddress("glGetTextureImage"));
  get_image(texture, 0, gl_rgba, gl_unsigned_byte, sizeof read, read);
  CHECK_EQ(std::memcmp(read, expected, sizeof read), 0);
  backend.shut_down(); }

TEST(opengl_backend_software, a_tiled_share_is_never_a_memory_object_and_a_layout_llvmpipe_does_not_list_is_refused)
{ if (skipped()) return;
  Udmabuf buffer(memory_bytes);
  if (!buffer.made()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  GlHostImportProbe::count_memory(OpenGlBackendProbe::import(backend));
  std::uint64_t name = 0u, detail = 0u;
  const av::SharedImageShape tiled(side, side, dxgi_r8g8b8a8_unorm, row_bytes, 0x0300000000606010ull, 0u, 0u);
  CHECK(!import_memory(backend, buffer.fd(), memory_bytes, tiled, name, detail));
  CHECK_EQ(GlHostImportProbe::asked, 0u);
  CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 0u);
  CHECK_EQ(name, 0u);
  const bool rows = import_memory(backend, buffer.fd(), memory_bytes,
                                  av::SharedImageShape(side, side, dxgi_r8g8b8a8_unorm, row_bytes), name, detail);
  CHECK_EQ(GlHostImportProbe::asked, 1u);
  if (rows) backend.release_object(AV_SHARED_MEMORY, name, detail);
  backend.shut_down(); }

TEST(opengl_backend_software, a_memory_object_imported_by_one_session_is_stored_into_by_a_session_sharing_its_context)
{ if (skipped() || foreign_memory_refused()) return;
  av::GlMemoryGroup group;
  OpenGlBackend     maker(executor_log.opengl());
  OpenGlBackend     user(executor_log.opengl());
  CHECK(maker.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(user.initialize(software().display(), nullptr, &maker, &group));
  use_plain_storage(user);
  Memfd         memfd(memory_bytes);
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(maker, memfd.fd(), memory_bytes, av::SharedImageShape(), name, detail));
  const unsigned texture = make_texture(user);
  CHECK(texture != 0u);
  CHECK(store_in_memory(user, texture, side, name, 0u));
  CHECK_EQ(stub_calls, 1u);
  CHECK_EQ(OpenGlBackendProbe::memories(maker).textured(), 1u);
  CHECK(OpenGlBackendProbe::memories(user).holds(static_cast<std::uint32_t>(name)));
  CHECK(delete_texture(user, texture));
  CHECK_EQ(OpenGlBackendProbe::memories(maker).textured(), 0u);
  user.shut_down();
  CHECK(OpenGlBackendProbe::memories(maker).holds(static_cast<std::uint32_t>(name)));
  maker.shut_down();
  CHECK_EQ(group.members(), 0u); }

TEST(opengl_backend_software, a_session_that_joined_no_group_cannot_store_into_another_session_s_memory)
{ if (skipped() || foreign_memory_refused()) return;
  OpenGlBackend maker(executor_log.opengl());
  OpenGlBackend user(executor_log.opengl());
  CHECK(maker.initialize(software().display(), nullptr, nullptr));
  CHECK(user.initialize(software().display(), nullptr, &maker));
  use_plain_storage(user);
  Memfd         memfd(memory_bytes);
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(maker, memfd.fd(), memory_bytes, av::SharedImageShape(), name, detail));
  const unsigned texture = make_texture(user);
  CHECK(store_in_memory(user, texture, side, name, 0u));
  CHECK_EQ(stub_calls, 0u);
  user.shut_down();
  maker.shut_down(); }

namespace {

bool lendable(av::GlSharedFences &fences, std::uint64_t token)
{
    void *const lent = fences.borrow(token, 0u);
    if (lent != nullptr) CHECK(!fences.give_back(lent));
    return lent != nullptr;
}

}

TEST(opengl_backend_software, a_backend_leaked_with_its_slot_leaves_its_share_group_and_takes_its_fences_with_it)
{ if (skipped()) return;
  constexpr std::uint64_t          kept_token = 0x51u, leaked_token = 0x52u;
  av::GlMemoryGroup                group;
  OpenGlBackend                    kept(executor_log.opengl());
  av::ObjectStorage<OpenGlBackend> slot;
  CHECK(kept.initialize(software().display(), nullptr, nullptr, &group));
  CHECK_EQ(slot.construct(executor_log.opengl()), av::Status::ok);
  CHECK(slot.object().initialize(software().display(), nullptr, &kept, &group));
  CHECK(fence_sync(kept, kept_token));
  CHECK(fence_sync(slot.object(), leaked_token));
  CHECK_EQ(group.members(), 2u);
  CHECK(lendable(group.fences(), leaked_token));
  slot.object().leave_device();
  CHECK_EQ(group.members(), 1u);
  CHECK(group.at(0u) == &OpenGlBackendProbe::memories(kept));
  CHECK(!lendable(group.fences(), leaked_token));
  CHECK(lendable(group.fences(), kept_token));
  CHECK(group.fences().invariants_hold());
  slot.forget();
  CHECK_EQ(slot.construct(executor_log.opengl()), av::Status::ok);
  CHECK(slot.object().initialize(software().display(), nullptr, nullptr));
  CHECK_EQ(group.members(), 1u);
  CHECK(group.at(0u) == &OpenGlBackendProbe::memories(kept));
  slot.object().shut_down();
  kept.shut_down();
  CHECK_EQ(group.members(), 0u);
  CHECK_EQ(group.fences().count(), 0u); }

namespace {

using IsBuffer = unsigned char (*)(unsigned);

constexpr std::uint32_t swept_names = 48u;

bool read_floats(OpenGlBackend &backend)
{
    constexpr unsigned gl_float = 0x1406u;
    std::uint8_t       reply[256];
    std::size_t        replied = 0u;
    return Command(av::glproto::kCmd_glReadPixels)
        .varint(0u)
        .varint(0u)
        .varint(2u)
        .varint(2u)
        .varint(gl_rgba)
        .varint(gl_float)
        .pod8(1u)
        .varint(64u)
        .run(backend, reply, sizeof reply, replied) &&
           replied == 65u;
}

unsigned make_buffer(OpenGlBackend &backend)
{
    std::uint8_t reply[32];
    std::size_t  replied = 0u;
    if (!Command(av::glproto::kCmd_glCreateBuffers).varint(1u).pod8(1u).varint(sizeof(unsigned)).run(backend, reply, sizeof reply, replied))
        return 0u;
    av::WireReader answer(reply, replied);
    std::uint64_t  bytes = 0u;
    unsigned       buffer = 0u;
    return answer.read_varint(bytes) && bytes == sizeof buffer && answer.read(&buffer, sizeof buffer) ? buffer : 0u;
}

bool delete_every_name(OpenGlBackend &backend)
{
    Command sweep(av::glproto::kCmd_glDeleteBuffers);
    sweep.varint(swept_names).pod8(1u).varint(swept_names * sizeof(unsigned));
    for (std::uint32_t name = 1u; name <= swept_names; name++) sweep.pod32(name);
    return sweep.run(backend);
}

}

TEST(opengl_backend_software, a_guest_delete_of_every_name_in_the_share_group_leaves_the_executor_s_own_buffers_alive)
{ if (skipped()) return;
  av::GlMemoryGroup group;
  OpenGlBackend     reader(executor_log.opengl());
  OpenGlBackend     sweeper(executor_log.opengl());
  CHECK(reader.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(sweeper.initialize(software().display(), nullptr, &reader, &group));
  CHECK(read_floats(reader));
  CHECK(group.reserved_buffers().count() >= 1u);
  const unsigned guest = make_buffer(sweeper);
  CHECK(guest != 0u && guest <= swept_names);
  CHECK(delete_every_name(sweeper));
  auto *const is_buffer = reinterpret_cast<IsBuffer>(eglGetProcAddress("glIsBuffer"));
  OpenGlBackendProbe::gl(reader);
  std::uint32_t held = 0u;
  for (unsigned name = 1u; name <= swept_names; name++) {
      if (!OpenGlBackendProbe::privates(reader).holds(name)) continue;
      held++;
      CHECK(is_buffer(name) != 0);
  }
  CHECK(held >= 1u);
  CHECK(is_buffer(guest) == 0);
  CHECK(read_floats(reader));
  CHECK(OpenGlBackendProbe::privates(reader).invariants_hold());
  reader.shut_down();
  sweeper.shut_down();
  CHECK_EQ(group.reserved_buffers().count(), 0u); }

TEST(opengl_backend_software, no_guest_command_binds_or_finds_a_buffer_the_executor_made_for_itself)
{ if (skipped()) return;
  constexpr unsigned gl_array_buffer = 0x8892u, gl_array_buffer_binding = 0x8894u;
  constexpr std::uint32_t invalid_operation_kind = 2u;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  CHECK(read_floats(backend));
  unsigned own = 0u;
  for (unsigned name = 1u; name <= swept_names && own == 0u; name++)
      if (OpenGlBackendProbe::privates(backend).holds(name)) own = name;
  CHECK(own != 0u);
  CHECK(Command(av::glproto::kCmd_glBindBuffer).varint(gl_array_buffer).varint(own).run(backend));
  GLint bound = -1;
  OpenGlBackendProbe::gl(backend).glGetIntegerv(gl_array_buffer_binding, &bound);
  CHECK_EQ(bound, 0);
  CHECK_EQ(OpenGlBackendProbe::errors(backend, invalid_operation_kind), 1u);
  std::uint8_t reply[16];
  std::size_t  replied = 0u;
  CHECK(Command(av::glproto::kCmd_glIsBuffer).varint(own).run(backend, reply, sizeof reply, replied));
  CHECK_EQ(replied, 1u);
  CHECK_EQ(reply[0], 0u);
  const unsigned guest = make_buffer(backend);
  CHECK(Command(av::glproto::kCmd_glBindBuffer).varint(gl_array_buffer).varint(guest).run(backend));
  OpenGlBackendProbe::gl(backend).glGetIntegerv(gl_array_buffer_binding, &bound);
  CHECK_EQ(bound, static_cast<GLint>(guest));
  CHECK(OpenGlBackendProbe::privates(backend).holds(own));
  CHECK(read_floats(backend));
  backend.shut_down(); }

TEST(opengl_backend_software, a_leaked_backend_gives_up_its_own_buffer_names_and_its_slot_makes_new_ones)
{ if (skipped()) return;
  av::GlMemoryGroup                group;
  OpenGlBackend                    kept(executor_log.opengl());
  av::ObjectStorage<OpenGlBackend> slot;
  CHECK(kept.initialize(software().display(), nullptr, nullptr, &group));
  CHECK_EQ(slot.construct(executor_log.opengl()), av::Status::ok);
  CHECK(slot.object().initialize(software().display(), nullptr, &kept, &group));
  CHECK(read_floats(slot.object()));
  CHECK(group.reserved_buffers().count() >= 1u);
  slot.object().leave_device();
  CHECK_EQ(group.reserved_buffers().count(), 0u);
  CHECK(OpenGlBackendProbe::privates(slot.object()).invariants_hold());
  slot.forget();
  CHECK_EQ(slot.construct(executor_log.opengl()), av::Status::ok);
  CHECK(slot.object().initialize(software().display(), nullptr, &kept, &group));
  CHECK(read_floats(slot.object()));
  CHECK(group.reserved_buffers().count() >= 1u);
  slot.object().shut_down();
  kept.shut_down();
  CHECK_EQ(group.reserved_buffers().count(), 0u); }

namespace {

unsigned make_texture_of(OpenGlBackend &backend, unsigned target)
{
    std::uint8_t reply[32];
    std::size_t  replied = 0u;
    if (!Command(av::glproto::kCmd_glCreateTextures).varint(target).varint(1u).pod8(1u).varint(sizeof(unsigned)).run(backend, reply, sizeof reply, replied))
        return 0u;
    av::WireReader answer(reply, replied);
    std::uint64_t  bytes = 0u;
    unsigned       texture = 0u;
    return answer.read_varint(bytes) && bytes == sizeof texture && answer.read(&texture, sizeof texture) ? texture : 0u;
}

}

namespace {

unsigned make_buffer_of(OpenGlBackend &backend)
{
    std::uint8_t reply[32];
    std::size_t  replied = 0u;
    if (!Command(av::glproto::kCmd_glCreateBuffers).varint(1u).pod8(1u).varint(sizeof(unsigned)).run(backend, reply, sizeof reply, replied))
        return 0u;
    av::WireReader answer(reply, replied);
    std::uint64_t  bytes = 0u;
    unsigned       buffer = 0u;
    return answer.read_varint(bytes) && bytes == sizeof buffer && answer.read(&buffer, sizeof buffer) ? buffer : 0u;
}

struct StoreState {
    std::uint32_t state = 9u;
    std::uint32_t flags = 9u;
    std::uint64_t size = 9u;
    std::uint32_t refused = 9u;
};

StoreState store_state_in(OpenGlBackend &backend, unsigned buffer)
{
    std::uint8_t reply[64];
    std::size_t  replied = 0u;
    StoreState   told;
    CHECK(Command(av::glmemproto::kCmd_BufferStorageState).pod32(buffer).run(backend, reply, sizeof reply, replied));
    av::WireReader answer(reply, replied);
    CHECK(answer.read_pod(told.state) && answer.read_pod(told.flags) && answer.read_pod(told.size) &&
          answer.read_pod(told.refused));
    return told;
}

}

TEST(opengl_backend_software, a_store_one_context_makes_is_answered_in_its_share_group_as_the_application_made_it_until_the_last_member_leaves)
{ if (skipped()) return;
  constexpr unsigned map_write = 0x0002u;
  av::GlMemoryGroup group;
  OpenGlBackend     maker(executor_log.opengl());
  OpenGlBackend     sharer(executor_log.opengl());
  CHECK(maker.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(sharer.initialize(software().display(), nullptr, &maker, &group));
  const unsigned buffer = make_buffer_of(maker);
  CHECK(buffer != 0u);
  CHECK(Command(av::glproto::kCmd_glNamedBufferStorage).varint(buffer).varint(64u).pod8(0u).varint(map_write).run(maker));
  StoreState told = store_state_in(sharer, buffer);
  CHECK_EQ(told.state, 2u);
  CHECK_EQ(told.flags, map_write);
  CHECK_EQ(told.size, 64u);
  CHECK_EQ(told.refused, 0u);
  CHECK_EQ(group.buffer_stores().count(), 1u);
  CHECK(Command(av::glproto::kCmd_glNamedBufferStorage).varint(buffer).varint(32u).pod8(0u).varint(map_write).run(sharer));
  told = store_state_in(sharer, buffer);
  CHECK_EQ(told.size, 64u);
  CHECK_EQ(told.refused, 1u);
  CHECK_EQ(store_state_in(maker, buffer).refused, 0u);
  maker.shut_down();
  CHECK_EQ(group.buffer_stores().count(), 1u);
  sharer.shut_down();
  CHECK_EQ(group.buffer_stores().count(), 0u);
  CHECK(group.buffer_stores().invariants_hold()); }

namespace {

bool stored_bytes_of(OpenGlBackend &backend, unsigned buffer, const std::uint8_t (&expected)[16])
{
    std::uint8_t held[16] = {};
    OpenGlBackendProbe::gl(backend).glGetNamedBufferSubData(buffer, 0, sizeof held, held);
    return std::memcmp(held, expected, sizeof held) == 0;
}

Command &carrying(Command &command, const std::uint8_t (&bytes)[16])
{
    command.pod8(1u).varint(sizeof bytes);
    for (const std::uint8_t byte : bytes) command.pod8(byte);
    return command;
}

bool sub_data(OpenGlBackend &backend, unsigned buffer, const std::uint8_t (&bytes)[16])
{
    Command command(av::glproto::kCmd_glNamedBufferSubData);
    return carrying(command.varint(buffer).varint(0u).varint(sizeof bytes), bytes).run(backend);
}

bool storage(OpenGlBackend &backend, unsigned buffer, const std::uint8_t (&bytes)[16], unsigned flags)
{
    Command command(av::glproto::kCmd_glNamedBufferStorage);
    return carrying(command.varint(buffer).varint(sizeof bytes), bytes).varint(flags).run(backend);
}

}

TEST(opengl_backend_software, a_sub_data_into_storage_made_without_dynamic_storage_is_refused_in_every_context_of_the_share_group)
{ if (skipped()) return;
  constexpr unsigned      map_write = 0x0002u, dynamic_storage = 0x0100u;
  constexpr std::uint32_t invalid_operation_kind = 2u;
  constexpr std::uint8_t  first[16] = {9u, 9u, 9u, 9u, 8u, 8u, 8u, 8u, 7u, 7u, 7u, 7u, 6u, 6u, 6u, 6u};
  constexpr std::uint8_t  written[16] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u};
  av::GlMemoryGroup group;
  OpenGlBackend     maker(executor_log.opengl());
  OpenGlBackend     sharer(executor_log.opengl());
  CHECK(maker.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(sharer.initialize(software().display(), nullptr, &maker, &group));
  const unsigned fixed = make_buffer_of(maker);
  const unsigned dynamic = make_buffer_of(maker);
  CHECK(fixed != 0u && dynamic != 0u);
  CHECK(storage(maker, fixed, first, map_write));
  CHECK(storage(maker, dynamic, first, map_write | dynamic_storage));
  CHECK(stored_bytes_of(maker, fixed, first));
  OpenGlBackend *const backends[] = {&maker, &sharer};
  for (OpenGlBackend *const backend : backends) {
      const std::uint32_t refused_before = OpenGlBackendProbe::errors(*backend, invalid_operation_kind);
      CHECK(sub_data(*backend, fixed, written));
      CHECK_EQ(OpenGlBackendProbe::errors(*backend, invalid_operation_kind), refused_before + 1u);
      CHECK(stored_bytes_of(*backend, fixed, first));
  }
  CHECK(sub_data(sharer, dynamic, written));
  CHECK_EQ(OpenGlBackendProbe::errors(sharer, invalid_operation_kind), 1u);
  CHECK(stored_bytes_of(sharer, dynamic, written));
  Command own(av::glmemproto::kCmd_WriteBuffer);
  own.pod32(fixed).pod64(0u).pod64(sizeof written).pod8(0u);
  for (const std::uint8_t byte : written) own.pod8(byte);
  CHECK(own.run(sharer));
  CHECK_EQ(OpenGlBackendProbe::errors(sharer, invalid_operation_kind), 1u);
  CHECK(stored_bytes_of(sharer, fixed, written));
  sharer.shut_down();
  maker.shut_down(); }

namespace {

std::uint32_t binding_asks = 0u;
void (*real_get_integerv)(GLenum, GLint *) = nullptr;

void counted_get_integerv(GLenum pname, GLint *value)
{
    constexpr GLenum array_buffer_binding = 0x8894u;
    if (pname == array_buffer_binding) binding_asks++;
    real_get_integerv(pname, value);
}

}

TEST(opengl_backend_software, a_sub_data_or_a_store_through_a_bound_target_asks_the_driver_for_no_binding)
{ if (skipped()) return;
  constexpr unsigned     array_buffer = 0x8892u, dynamic_storage = 0x0100u;
  constexpr std::uint8_t first[16] = {9u, 9u, 9u, 9u, 8u, 8u, 8u, 8u, 7u, 7u, 7u, 7u, 6u, 6u, 6u, 6u};
  constexpr std::uint8_t written[16] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u};
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  const unsigned buffer = make_buffer_of(backend);
  CHECK(buffer != 0u);
  CHECK(Command(av::glproto::kCmd_glBindBuffer).varint(array_buffer).varint(buffer).run(backend));
  av::glproto::RealGl &gl = OpenGlBackendProbe::writable(backend);
  real_get_integerv = gl.glGetIntegerv;
  gl.glGetIntegerv = counted_get_integerv;
  binding_asks = 0u;
  Command store(av::glproto::kCmd_glBufferStorage);
  CHECK(carrying(store.varint(array_buffer).varint(sizeof first), first).varint(dynamic_storage).run(backend));
  CHECK(binding_asks <= 1u);
  binding_asks = 0u;
  for (std::uint32_t round = 0u; round < 100u; round++) {
      Command sub(av::glproto::kCmd_glBufferSubData);
      CHECK(carrying(sub.varint(array_buffer).varint(0u).varint(sizeof written), written).run(backend));
  }
  CHECK_EQ(binding_asks, 0u);
  CHECK(stored_bytes_of(backend, buffer, written));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 2u), 0u);
  gl.glGetIntegerv = real_get_integerv;
  backend.shut_down(); }

TEST(opengl_backend_software, a_bind_the_gl_refuses_leaves_the_binding_that_calls_through_the_target_use)
{ if (skipped()) return;
  constexpr unsigned      uniform_buffer = 0x8A11u, map_write = 0x0002u, static_draw = 0x88E4u;
  constexpr unsigned      far_index = 1u << 20;
  constexpr std::uint32_t invalid_value_kind = 1u, invalid_operation_kind = 2u;
  constexpr std::uint8_t  first[16] = {9u, 9u, 9u, 9u, 8u, 8u, 8u, 8u, 7u, 7u, 7u, 7u, 6u, 6u, 6u, 6u};
  constexpr std::uint8_t  written[16] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u};
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  const unsigned bound = make_buffer_of(backend);
  const unsigned refused = make_buffer_of(backend);
  CHECK(bound != 0u && refused != 0u);
  Command made(av::glproto::kCmd_glNamedBufferData);
  CHECK(carrying(made.varint(bound).varint(sizeof first), first).varint(static_draw).run(backend));
  CHECK(storage(backend, refused, first, map_write));
  CHECK(Command(av::glproto::kCmd_glBindBuffer).varint(uniform_buffer).varint(bound).run(backend));
  CHECK(Command(av::glproto::kCmd_glBindBufferBase).varint(uniform_buffer).varint(far_index).varint(refused).run(backend));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, invalid_value_kind), 1u);
  Command sub(av::glproto::kCmd_glBufferSubData);
  CHECK(carrying(sub.varint(uniform_buffer).varint(0u).varint(sizeof written), written).run(backend));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, invalid_operation_kind), 0u);
  CHECK(stored_bytes_of(backend, bound, written));
  CHECK(stored_bytes_of(backend, refused, first));
  Command data(av::glproto::kCmd_glBufferData);
  CHECK(data.varint(uniform_buffer).varint(48u).pod8(0u).varint(static_draw).run(backend));
  CHECK_EQ(store_state_in(backend, bound).size, 48u);
  CHECK_EQ(store_state_in(backend, refused).size, 16u);
  CHECK_EQ(store_state_in(backend, refused).flags, map_write);
  backend.shut_down(); }

namespace {

bool store_data(OpenGlBackend &backend, std::uint64_t offset, const std::uint8_t (&bytes)[16])
{
    Command command(av::glmemproto::kCmd_StoreData);
    command.pod64(offset).pod64(sizeof bytes).pod8(0u);
    for (const std::uint8_t byte : bytes) command.pod8(byte);
    return command.run(backend);
}

}

TEST(opengl_backend_software, the_data_after_a_store_the_gl_refuses_is_dropped_and_after_one_it_takes_fills_that_store)
{ if (skipped()) return;
  constexpr unsigned      array_buffer = 0x8892u, map_write = 0x0002u, static_draw = 0x88E4u;
  constexpr std::uint32_t invalid_operation_kind = 2u;
  constexpr std::uint8_t  first[16] = {9u, 9u, 9u, 9u, 8u, 8u, 8u, 8u, 7u, 7u, 7u, 7u, 6u, 6u, 6u, 6u};
  constexpr std::uint8_t  written[16] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u};
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  const unsigned kept = make_buffer_of(backend);
  const unsigned data = make_buffer_of(backend);
  const unsigned fixed = make_buffer_of(backend);
  const unsigned late = make_buffer_of(backend);
  CHECK(kept != 0u && data != 0u && fixed != 0u && late != 0u);
  CHECK(storage(backend, kept, first, map_write));
  CHECK(Command(av::glproto::kCmd_glNamedBufferStorage).varint(kept).varint(16u).pod8(0u).varint(map_write).run(backend));
  CHECK(store_data(backend, 0u, written));
  CHECK(Command(av::glproto::kCmd_glBindBuffer).varint(array_buffer).varint(kept).run(backend));
  CHECK(Command(av::glproto::kCmd_glBufferData).varint(array_buffer).varint(16u).pod8(0u).varint(static_draw).run(backend));
  CHECK(store_data(backend, 0u, written));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, invalid_operation_kind), 2u);
  CHECK(stored_bytes_of(backend, kept, first));
  CHECK(Command(av::glproto::kCmd_glNamedBufferData).varint(data).varint(16u).pod8(0u).varint(static_draw).run(backend));
  CHECK(store_data(backend, 0u, written));
  CHECK(stored_bytes_of(backend, data, written));
  CHECK(Command(av::glproto::kCmd_glNamedBufferStorage).varint(fixed).varint(16u).pod8(0u).varint(map_write).run(backend));
  CHECK(store_data(backend, 0u, written));
  CHECK(stored_bytes_of(backend, fixed, written));
  CHECK(Command(av::glproto::kCmd_glNamedBufferStorage).varint(late).varint(16u).pod8(0u).varint(map_write).run(backend));
  CHECK(Command(av::glproto::kCmd_glDeleteBuffers).varint(1u).pod8(1u).varint(sizeof(unsigned)).pod32(0u).run(backend));
  CHECK(store_data(backend, 0u, written));
  CHECK(!stored_bytes_of(backend, late, written));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, invalid_operation_kind), 2u);
  backend.shut_down(); }

namespace {

constexpr unsigned      pin_static_draw = 0x88E4u;
constexpr std::uint32_t pin_invalid_operation_kind = 2u;
constexpr std::uint8_t  pinned_bytes[16] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u};
constexpr std::uint8_t  later_bytes[16] = {9u, 9u, 9u, 9u, 8u, 8u, 8u, 8u, 7u, 7u, 7u, 7u, 6u, 6u, 6u, 6u};

bool pin(OpenGlBackend &backend, unsigned buffer, std::uint64_t memory, std::uint64_t offset)
{
    return Command(av::glmemproto::kCmd_PinBuffer)
        .pod32(buffer)
        .pod64(memory)
        .pod64(offset)
        .pod64(sizeof pinned_bytes)
        .pod32(pin_static_draw)
        .run(backend);
}

bool delete_buffer(OpenGlBackend &backend, unsigned buffer)
{
    return Command(av::glproto::kCmd_glDeleteBuffers).varint(1u).pod8(1u).varint(sizeof(unsigned)).pod32(buffer).run(backend);
}

// A session's import of a lent piece: the session holds the only reference once the guest's allocation is gone.
av::SourceMemory &imported(av::LentPages &lent, OpenGlBackend &backend, std::uint64_t piece, std::uint64_t &handle)
{
    av::SourceMemory &pages = lent.take(piece);
    lent.give_back(piece);
    CHECK(backend.adopt(pages, av::BlobRole(av::BlobRole::Kind::plain, 0u), handle));
    std::memcpy(pages.pointer() + 0x100u, pinned_bytes, sizeof pinned_bytes);
    return pages;
}

// The session's retirement of the import: what ContextSession::retire_blob does when the guest gives the memory back.
void retired(OpenGlBackend &backend, av::SourceMemory &pages, std::uint64_t handle)
{
    backend.abandon(pages, handle);
    pages.owner()->release(pages);
}

// Before the GL reads pinned pages the guest gave back: were they unmapped, the read would fault, so a lifetime that
// lets them go too early fails here instead.
bool still_mapped(const av::LentPages &lent, std::uint32_t unmapped)
{
    CHECK_EQ(lent.unmapped(), unmapped);
    return lent.unmapped() == unmapped;
}

}

TEST(opengl_backend_software, a_pin_is_the_host_gl_s_own_pin_of_the_lent_pages_and_a_glBufferData_through_any_target_re_specifies_it)
{ if (skipped()) return;
  constexpr unsigned array_buffer = 0x8892u;
  av::LentPages      lent;
  av::GlMemoryGroup  group;
  OpenGlBackend      backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(OpenGlBackendProbe::import(backend).pins_pages());
  std::uint64_t     handle = 0u;
  av::SourceMemory &pages = imported(lent, backend, 1u, handle);
  const unsigned    buffer = make_buffer_of(backend);
  CHECK(pin(backend, buffer, handle, 0x100u));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, pin_invalid_operation_kind), 0u);
  CHECK_EQ(group.pinned_pages().pinned(), 1u);
  CHECK(stored_bytes_of(backend, buffer, pinned_bytes));
  std::memcpy(pages.pointer() + 0x100u, later_bytes, sizeof later_bytes);
  CHECK(stored_bytes_of(backend, buffer, later_bytes));
  StoreState told = store_state_in(backend, buffer);
  CHECK_EQ(told.state, 4u);
  CHECK_EQ(told.size, sizeof pinned_bytes);
  CHECK(Command(av::glproto::kCmd_glBindBuffer).varint(array_buffer).varint(buffer).run(backend));
  CHECK(Command(av::glproto::kCmd_glBufferData).varint(array_buffer).varint(16u).pod8(0u).varint(pin_static_draw).run(backend));
  CHECK(store_data(backend, 0u, pinned_bytes));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, pin_invalid_operation_kind), 0u);
  CHECK_EQ(group.pinned_pages().pinned(), 0u);
  CHECK_EQ(store_state_in(backend, buffer).state, 1u);
  CHECK(stored_bytes_of(backend, buffer, pinned_bytes));
  CHECK_EQ(std::memcmp(pages.pointer() + 0x100u, later_bytes, sizeof later_bytes), 0);
  CHECK(pin(backend, buffer, handle, 0x100u));
  CHECK(stored_bytes_of(backend, buffer, later_bytes));
  CHECK(pin(backend, buffer, handle, 0x100u));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, pin_invalid_operation_kind), 0u);
  CHECK_EQ(group.pinned_pages().pinned(), 1u);
  backend.end_batch();
  CHECK(backend.drain(av::GenerousBudget().budget()));
  CHECK_EQ(group.pinned_pages().ending(), 0u);
  CHECK_EQ(pages.references(), 2u);
  retired(backend, pages, handle);
  if (still_mapped(lent, 0u)) CHECK(stored_bytes_of(backend, buffer, later_bytes));
  backend.shut_down();
  CHECK_EQ(lent.unmapped(), 1u); }

TEST(opengl_backend_software, the_pages_under_a_pin_stay_mapped_after_the_guest_gives_them_back_until_the_last_batch_that_read_them_is_done)
{ if (skipped()) return;
  av::LentPages     lent;
  av::GlMemoryGroup group;
  OpenGlBackend     backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr, &group));
  std::uint64_t     handle = 0u;
  av::SourceMemory &pages = imported(lent, backend, 1u, handle);
  const unsigned    buffer = make_buffer_of(backend);
  const unsigned    copy = make_buffer_of(backend);
  CHECK(Command(av::glproto::kCmd_glNamedBufferData).varint(copy).varint(16u).pod8(0u).varint(pin_static_draw).run(backend));
  CHECK(pin(backend, buffer, handle, 0x100u));
  retired(backend, pages, handle);
  if (still_mapped(lent, 0u)) {
      CHECK(Command(av::glproto::kCmd_glCopyNamedBufferSubData).varint(buffer).varint(copy).varint(0u).varint(0u).varint(16u).run(backend));
      CHECK(stored_bytes_of(backend, copy, pinned_bytes));
  }
  CHECK(delete_buffer(backend, buffer));
  CHECK_EQ(group.pinned_pages().ending(), 1u);
  CHECK(backend.poll() || true);
  CHECK_EQ(lent.unmapped(), 0u);
  backend.end_batch();
  CHECK_EQ(lent.unmapped(), 0u);
  CHECK(backend.drain(av::GenerousBudget().budget()));
  CHECK_EQ(lent.unmapped(), 1u);
  CHECK_EQ(group.pinned_pages().ending(), 0u);
  CHECK(group.pinned_pages().invariants_hold());
  backend.shut_down(); }

TEST(opengl_backend_software, a_pin_another_context_of_the_share_group_ends_gives_its_pages_back_only_once_every_context_finished_its_work)
{ if (skipped()) return;
  av::LentPages     lent;
  av::GlMemoryGroup group;
  OpenGlBackend     maker(executor_log.opengl());
  OpenGlBackend     sharer(executor_log.opengl());
  CHECK(maker.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(sharer.initialize(software().display(), nullptr, &maker, &group));
  std::uint64_t     handle = 0u;
  av::SourceMemory &pages = imported(lent, maker, 1u, handle);
  const unsigned    buffer = make_buffer_of(maker);
  CHECK(pin(maker, buffer, handle, 0x100u));
  retired(maker, pages, handle);
  const unsigned copy = make_buffer_of(sharer);
  CHECK(Command(av::glproto::kCmd_glNamedBufferData).varint(copy).varint(16u).pod8(0u).varint(pin_static_draw).run(sharer));
  if (still_mapped(lent, 0u))
      CHECK(Command(av::glproto::kCmd_glCopyNamedBufferSubData).varint(buffer).varint(copy).varint(0u).varint(0u).varint(16u).run(sharer));
  CHECK(delete_buffer(sharer, buffer));
  maker.end_batch();
  CHECK(maker.drain(av::GenerousBudget().budget()));
  CHECK_EQ(lent.unmapped(), 0u);
  sharer.end_batch();
  CHECK(sharer.drain(av::GenerousBudget().budget()));
  CHECK_EQ(lent.unmapped(), 1u);
  CHECK(stored_bytes_of(sharer, copy, pinned_bytes));
  std::uint64_t     second = 0u;
  av::SourceMemory &more = imported(lent, sharer, 2u, second);
  const unsigned    kept = make_buffer_of(sharer);
  CHECK(pin(sharer, kept, second, 0x100u));
  retired(sharer, more, second);
  sharer.shut_down();
  if (still_mapped(lent, 1u)) CHECK(stored_bytes_of(maker, kept, pinned_bytes));
  maker.shut_down();
  CHECK_EQ(lent.unmapped(), 2u);
  CHECK(group.pinned_pages().invariants_hold()); }

// A leaked session's context is never torn down, and the thread wedged in it may still run what it issued: the pages
// under its group's pins outlive every other context of the group and the guest's own allocation. The leaked backend
// is shut down only to end the test.
TEST(opengl_backend_software, the_pages_under_a_pin_a_leaked_context_may_still_read_stay_mapped_after_the_rest_of_its_share_group_is_gone)
{ if (skipped()) return;
  av::LentPages     lent;
  av::GlMemoryGroup group;
  OpenGlBackend     kept(executor_log.opengl());
  OpenGlBackend     leaked(executor_log.opengl());
  CHECK(kept.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(leaked.initialize(software().display(), nullptr, &kept, &group));
  std::uint64_t     handle = 0u;
  av::SourceMemory &pages = imported(lent, leaked, 1u, handle);
  const unsigned    buffer = make_buffer_of(leaked);
  CHECK(pin(leaked, buffer, handle, 0x100u));
  retired(leaked, pages, handle);
  leaked.leave_device();
  CHECK_EQ(group.pinned_pages().kept_for_good(), 1u);
  kept.end_batch();
  CHECK(kept.drain(av::GenerousBudget().budget()));
  kept.shut_down();
  if (still_mapped(lent, 0u)) CHECK(stored_bytes_of(leaked, buffer, pinned_bytes));
  CHECK(group.pinned_pages().invariants_hold());
  leaked.shut_down(); }

TEST(opengl_backend_software, a_context_leaked_once_its_fences_were_reached_holds_no_pin_of_its_share_group)
{ if (skipped()) return;
  av::LentPages     lent;
  av::GlMemoryGroup group;
  OpenGlBackend     kept(executor_log.opengl());
  OpenGlBackend     leaked(executor_log.opengl());
  CHECK(kept.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(leaked.initialize(software().display(), nullptr, &kept, &group));
  std::uint64_t     handle = 0u;
  av::SourceMemory &pages = imported(lent, leaked, 1u, handle);
  const unsigned    buffer = make_buffer_of(leaked);
  CHECK(pin(leaked, buffer, handle, 0x100u));
  retired(leaked, pages, handle);
  leaked.end_batch();
  CHECK(leaked.drain(av::GenerousBudget().budget()));
  leaked.leave_device();
  CHECK_EQ(group.pinned_pages().kept_for_good(), 0u);
  CHECK(delete_buffer(kept, buffer));
  kept.end_batch();
  CHECK(kept.drain(av::GenerousBudget().budget()));
  CHECK_EQ(lent.unmapped(), 1u);
  CHECK(group.pinned_pages().invariants_hold());
  kept.shut_down();
  leaked.shut_down(); }

namespace {

av::GlErrorWord error_counts(OpenGlBackend &backend)
{
    std::uint8_t reply[16];
    std::size_t  replied = 0u;
    CHECK(Command(av::glproto::kCmd_glGetError).run(backend, reply, sizeof reply, replied));
    av::WireReader answer(reply, replied);
    std::uint64_t  counts = 0u;
    CHECK(answer.read_varint(counts));
    return av::GlErrorWord(counts);
}

}

// A context without an arena reads its errors only through glGetError's answer, which carries the counts the arena
// would publish: the executor's own errors and the GL's, which every answered command takes off the GL.
TEST(opengl_backend_software, glGetError_is_answered_with_the_counts_of_the_executor_s_errors_and_the_gl_s)
{ if (skipped()) return;
  constexpr std::uint32_t invalid_enum_kind = 0u, invalid_operation_kind = 2u;
  constexpr unsigned      not_a_capability = 0xFFFFu;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  const unsigned buffer = make_buffer_of(backend);
  CHECK(pin(backend, buffer, 1u, 0u));
  av::GlErrorWord counts = error_counts(backend);
  CHECK(counts.published());
  CHECK_EQ(counts.count(invalid_operation_kind), 1u);
  CHECK_EQ(counts.count(invalid_enum_kind), 0u);
  CHECK(Command(av::glproto::kCmd_glEnable).varint(not_a_capability).run(backend));
  CHECK(Command(av::glproto::kCmd_glIsBuffer).varint(buffer).run(backend));
  counts = error_counts(backend);
  CHECK_EQ(counts.count(invalid_enum_kind), 1u);
  CHECK_EQ(counts.count(invalid_operation_kind), 1u);
  CHECK(Command(av::glproto::kCmd_glEnable).varint(not_a_capability).run(backend));
  CHECK_EQ(error_counts(backend).count(invalid_enum_kind), 2u);
  backend.shut_down(); }

TEST(opengl_backend_software, a_pin_of_memory_the_context_was_not_lent_or_past_its_end_is_refused_and_keeps_no_pages)
{ if (skipped()) return;
  av::LentPages     lent;
  av::GlMemoryGroup group;
  OpenGlBackend     backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr, &group));
  std::uint64_t     handle = 0u;
  av::SourceMemory &pages = imported(lent, backend, 1u, handle);
  const unsigned    buffer = make_buffer_of(backend);
  CHECK(pin(backend, buffer, handle + 1u, 0x100u));
  CHECK(pin(backend, buffer, handle, 0x4000u - 8u));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, pin_invalid_operation_kind), 2u);
  CHECK_EQ(pages.references(), 1u);
  CHECK_EQ(group.pinned_pages().pinned(), 0u);
  retired(backend, pages, handle);
  CHECK_EQ(lent.unmapped(), 1u);
  backend.shut_down(); }

TEST(opengl_backend_software, a_pin_over_a_glBufferData_store_gives_back_that_store_s_charge_and_a_glBufferData_over_the_pin_charges_its_own)
{ if (skipped()) return;
  constexpr std::uint64_t mib = 1ull << 20;
  av::LentPages     lent;
  av::GlMemoryGroup group;
  av::VramLedger    ledger;
  ledger.learn(64u * mib);
  OpenGlBackend backend(executor_log.opengl());
  backend.use_vram(&ledger, nullptr);
  CHECK(backend.initialize(software().display(), nullptr, nullptr, &group));
  std::uint64_t     handle = 0u;
  av::SourceMemory &pages = imported(lent, backend, 1u, handle);
  const unsigned    buffer = make_buffer_of(backend);
  CHECK(Command(av::glproto::kCmd_glNamedBufferData).varint(buffer).varint(mib).pod8(0u).varint(pin_static_draw).run(backend));
  CHECK_EQ(ledger.used(), mib);
  CHECK(pin(backend, buffer, handle, 0x100u));
  CHECK_EQ(OpenGlBackendProbe::errors(backend, pin_invalid_operation_kind), 0u);
  CHECK_EQ(ledger.used(), 0u);
  CHECK(stored_bytes_of(backend, buffer, pinned_bytes));
  CHECK(Command(av::glproto::kCmd_glNamedBufferData).varint(buffer).varint(16u).pod8(0u).varint(pin_static_draw).run(backend));
  CHECK_EQ(ledger.used(), 16u);
  CHECK_EQ(group.pinned_pages().pinned(), 0u);
  backend.end_batch();
  CHECK(backend.drain(av::GenerousBudget().budget()));
  retired(backend, pages, handle);
  backend.shut_down();
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(lent.unmapped(), 1u); }

TEST(opengl_backend_software, a_cube_map_or_array_a_sibling_made_is_charged_every_face_and_layer_when_stored_by_name)
{ if (skipped()) return;
  constexpr std::uint64_t mib = 1ull << 20;
  constexpr unsigned      cube_map = 0x8513u, array_2d = 0x8C1Au;
  av::GlMemoryGroup group;
  av::VramLedger    ledger;
  ledger.learn(64u * mib);
  OpenGlBackend maker(executor_log.opengl());
  OpenGlBackend storer(executor_log.opengl());
  storer.use_vram(&ledger, nullptr);
  CHECK(maker.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(storer.initialize(software().display(), nullptr, &maker, &group));
  const unsigned cube = make_texture_of(maker, cube_map);
  const unsigned layers = make_texture_of(maker, array_2d);
  CHECK(cube != 0u && layers != 0u);
  CHECK(Command(av::glproto::kCmd_glTextureStorage2D).varint(cube).varint(1u).varint(gl_rgba8).varint(512u).varint(512u).run(storer));
  CHECK_EQ(ledger.used(), 6u * mib);
  CHECK(Command(av::glproto::kCmd_glTextureStorage3D).varint(layers).varint(2u).varint(gl_rgba8).varint(512u).varint(512u).varint(4u).run(storer));
  CHECK_EQ(ledger.used(), 11u * mib);
  storer.shut_down();
  maker.shut_down();
  CHECK_EQ(ledger.used(), 0u); }

TEST(opengl_backend_software, a_texture_stays_charged_while_any_context_of_its_share_group_lives_and_a_leak_never_refunds_it)
{ if (skipped()) return;
  constexpr std::uint64_t mib = 1ull << 20;
  av::GlMemoryGroup                group;
  av::VramLedger                   ledger;
  ledger.learn(64u * mib);
  OpenGlBackend                    maker(executor_log.opengl());
  OpenGlBackend                    kept(executor_log.opengl());
  maker.use_vram(&ledger, nullptr);
  kept.use_vram(&ledger, nullptr);
  CHECK(maker.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(kept.initialize(software().display(), nullptr, &maker, &group));
  const unsigned texture = make_texture_of(maker, gl_texture_2d);
  CHECK(Command(av::glproto::kCmd_glTextureStorage2D).varint(texture).varint(1u).varint(gl_rgba8).varint(512u).varint(512u).run(maker));
  CHECK_EQ(ledger.used(), mib);
  maker.shut_down();
  CHECK_EQ(ledger.used(), mib);
  CHECK_EQ(group.vram_books().members(), 1u);
  CHECK_EQ(group.group_books().books(), 1u);
  CHECK(Command(av::glproto::kCmd_glDeleteTextures).varint(1u).pod8(1u).varint(sizeof texture).pod32(texture).run(kept));
  CHECK_EQ(ledger.used(), 0u);
  av::ObjectStorage<OpenGlBackend> leaked;
  CHECK_EQ(leaked.construct(executor_log.opengl()), av::Status::ok);
  leaked.object().use_vram(&ledger, nullptr);
  CHECK(leaked.object().initialize(software().display(), nullptr, &kept, &group));
  const unsigned held = make_texture_of(leaked.object(), gl_texture_2d);
  CHECK(Command(av::glproto::kCmd_glTextureStorage2D).varint(held).varint(1u).varint(gl_rgba8).varint(512u).varint(512u).run(leaked.object()));
  leaked.object().leave_device();
  leaked.forget();
  kept.shut_down();
  CHECK_EQ(group.vram_books().members(), 0u);
  CHECK_EQ(ledger.used(), mib); }

TEST(opengl_backend_software, a_share_group_on_two_ledgers_gives_each_charge_back_to_the_ledger_it_was_made_on_whoever_ends_it)
{ if (skipped()) return;
  constexpr std::uint64_t mib = 1ull << 20;
  constexpr unsigned      stream_draw = 0x88E0u;
  av::GlMemoryGroup       group;
  av::VramLedger          near;
  av::VramLedger          far;
  near.learn(64u * mib);
  far.learn(64u * mib);
  OpenGlBackend maker(executor_log.opengl());
  OpenGlBackend away(executor_log.opengl());
  maker.use_vram(&near, nullptr);
  away.use_vram(&far, nullptr);
  CHECK(maker.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(away.initialize(software().display(), nullptr, &maker, &group));
  CHECK_EQ(group.group_books().books(), 2u);
  const unsigned texture = make_texture_of(away, gl_texture_2d);
  CHECK(Command(av::glproto::kCmd_glTextureStorage2D).varint(texture).varint(1u).varint(gl_rgba8).varint(512u).varint(512u).run(away));
  CHECK_EQ(far.used(), mib);
  CHECK(Command(av::glproto::kCmd_glDeleteTextures).varint(1u).pod8(1u).varint(sizeof texture).pod32(texture).run(maker));
  CHECK_EQ(far.used(), 0u);
  const unsigned buffer = make_buffer_of(away);
  CHECK(Command(av::glproto::kCmd_glNamedBufferData).varint(buffer).varint(2u * mib).pod8(0u).varint(stream_draw).run(away));
  CHECK_EQ(far.used(), 2u * mib);
  CHECK(Command(av::glproto::kCmd_glNamedBufferData).varint(buffer).varint(mib).pod8(0u).varint(stream_draw).run(maker));
  CHECK_EQ(far.used(), 0u);
  CHECK_EQ(near.used(), mib);
  CHECK(delete_buffer(away, buffer));
  CHECK_EQ(near.used(), 0u);
  away.shut_down();
  CHECK_EQ(group.group_books().books(), 1u);
  maker.shut_down();
  CHECK_EQ(group.vram_books().members(), 0u); }

TEST(opengl_backend_software, a_sync_a_sibling_is_waiting_on_outlives_its_owner_s_delete_and_the_sibling_deletes_it_after_its_command)
{ if (skipped()) return;
  constexpr unsigned gpu_commands_complete = 0x9117u;
  constexpr std::uint64_t token = 77u, kept_token = 78u;
  av::GlMemoryGroup group;
  OpenGlBackend     owner(executor_log.opengl());
  OpenGlBackend     waiter(executor_log.opengl());
  CHECK(owner.initialize(software().display(), nullptr, nullptr, &group));
  CHECK(waiter.initialize(software().display(), nullptr, &owner, &group));
  const av::glproto::RealGl &gl = OpenGlBackendProbe::gl(owner);
  GLsync const sync = gl.glFenceSync(gpu_commands_complete, 0u);
  GLsync const kept = gl.glFenceSync(gpu_commands_complete, 0u);
  CHECK(owner.bind_fence(token, sync));
  CHECK(owner.bind_fence(kept_token, kept));
  CHECK(waiter.fence_for(token) == sync);
  OpenGlBackendProbe::gl(owner);
  CHECK(owner.forget_fence(token) == nullptr);
  CHECK(gl.glIsSync(sync) != 0);
  CHECK(Command(av::glproto::kCmd_glFlush).run(waiter));
  OpenGlBackendProbe::gl(owner);
  CHECK(gl.glIsSync(sync) == 0);
  CHECK(waiter.fence_for(kept_token) == kept);
  CHECK(Command(av::glproto::kCmd_glFlush).run(waiter));
  OpenGlBackendProbe::gl(owner);
  CHECK(gl.glIsSync(kept) != 0);
  CHECK(owner.forget_fence(kept_token) == kept);
  gl.glDeleteSync(kept);
  CHECK_EQ(group.fences().count(), 0u);
  CHECK(group.fences().invariants_hold());
  waiter.shut_down();
  owner.shut_down(); }

TEST(opengl_backend_software, a_row_pitch_shorter_than_a_row_makes_no_image_and_the_memory_is_still_imported)
{ if (skipped() || foreign_memory_refused()) return;
  Udmabuf buffer(memory_bytes);
  if (!buffer.made()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(backend, buffer.fd(), memory_bytes,
                      av::SharedImageShape(side, side, dxgi_r8g8b8a8_unorm, row_bytes - 4u), name, detail));
  CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 0u);
  CHECK(OpenGlBackendProbe::memories(backend).holds(static_cast<std::uint32_t>(name)));
  backend.shut_down(); }

TEST(opengl_backend_software, a_dma_buf_whose_shape_the_image_does_not_cover_goes_through_the_memory_object)
{ if (skipped() || foreign_memory_refused()) return;
  Udmabuf buffer(memory_bytes);
  if (!buffer.made()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  use_plain_storage(backend);
  std::uint64_t name = 0u, detail = 0u;
  const av::SharedImageShape shape(side, side, dxgi_r8g8b8a8_unorm, row_bytes);
  CHECK(import_memory(backend, buffer.fd(), memory_bytes, shape, name, detail));
  CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 1u);
  const unsigned texture = make_texture(backend);
  CHECK(store_in_memory(backend, texture, side / 2u, name, 0u));
  CHECK_EQ(stub_calls, 1u);
  const unsigned wide = make_texture(backend);
  CHECK(store_in_memory(backend, wide, side, side / 2u, name, 0u, gl_rgba8));
  CHECK_EQ(stub_calls, 2u);
  const unsigned tall = make_texture(backend);
  CHECK(store_in_memory(backend, tall, side / 2u, side, name, 0u, gl_rgba8));
  CHECK_EQ(stub_calls, 3u);
  const unsigned shifted = make_texture(backend);
  CHECK(store_in_memory(backend, shifted, side, name, 4096u));
  CHECK_EQ(stub_calls, 4u);
  const unsigned srgb = make_texture(backend);
  CHECK(store_in_memory(backend, srgb, side, name, 0u, gl_srgb8_alpha8));
  CHECK_EQ(stub_calls, 4u);
  const unsigned packed = make_texture(backend);
  CHECK(store_in_memory(backend, packed, side, name, 0u, gl_rgb565));
  CHECK_EQ(stub_calls, 5u);
  backend.shut_down(); }

namespace {

using GetError = unsigned (*)();

unsigned host_gl_error(OpenGlBackend &backend)
{
    OpenGlBackendProbe::gl(backend);
    auto *const get_error = reinterpret_cast<GetError>(eglGetProcAddress("glGetError"));
    unsigned    first = 0u;
    for (unsigned error = get_error(); error != 0u; error = get_error())
        if (first == 0u) first = error;
    return first;
}

bool store_buffer_in_memory(OpenGlBackend &backend, unsigned buffer, std::uint64_t bytes, std::uint64_t memory)
{
    return Command(av::glproto::kCmd_glNamedBufferStorageMemEXT).varint(buffer).varint(bytes).varint(memory).varint(0u).run(backend);
}

}

TEST(opengl_backend_software, a_dma_buf_the_host_gl_refuses_as_memory_is_shared_as_an_image_that_only_a_whole_image_texture_can_use)
{ if (skipped()) return;
  Udmabuf buffer(memory_bytes);
  if (!buffer.made()) return;
  for (std::uint32_t texel = 0u; texel < side * side; texel++) buffer.pixels()[texel] = 0xFF000000u | (texel * 0x030102u);
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  GlHostImportProbe::refuse_memory(OpenGlBackendProbe::import(backend));
  use_plain_storage(backend);
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(backend, buffer.fd(), memory_bytes, av::SharedImageShape(side, side, dxgi_r8g8b8a8_unorm, row_bytes),
                      name, detail));
  CHECK(name != 0u);
  CHECK_EQ(host_gl_error(backend), 0u);
  for (std::uint32_t kind = 0u; kind < 8u; kind++) CHECK_EQ(OpenGlBackendProbe::errors(backend, kind), 0u);
  CHECK(OpenGlBackendProbe::memories(backend).holds(static_cast<std::uint32_t>(name)));
  CHECK(!OpenGlBackendProbe::memories(backend).backed(static_cast<std::uint32_t>(name)));
  CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 1u);

  const unsigned texture = make_texture(backend);
  CHECK(store_in_memory(backend, texture, side, name, 0u));
  CHECK_EQ(stub_calls, 0u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).textured(), 1u);
  std::uint32_t read[side * side] = {};
  auto *const get_image = reinterpret_cast<GetTextureImage>(eglGetProcAddress("glGetTextureImage"));
  get_image(texture, 0, gl_rgba, gl_unsigned_byte, sizeof read, read);
  CHECK_EQ(std::memcmp(read, buffer.pixels(), sizeof read), 0);

  CHECK(store_in_memory(backend, make_texture(backend), side / 2u, name, 0u));
  CHECK(store_in_memory(backend, make_texture(backend), side, name, 4096u));
  CHECK(store_in_memory(backend, make_texture(backend), side, name, 0u, gl_rgb565));
  CHECK(store_buffer_in_memory(backend, 1u, 4096u, name));
  CHECK_EQ(stub_calls, 0u);
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 2u), 4u);
  CHECK_EQ(OpenGlBackendProbe::errors(backend, 1u), 0u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).textured(), 1u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).placed(), 0u);

  CHECK(delete_texture(backend, texture));
  backend.release_object(AV_SHARED_MEMORY, name, detail);
  CHECK(Command(av::glproto::kCmd_glFlush).run(backend));
  backend.end_batch();
  CHECK(backend.drain(av::GenerousBudget().budget()));
  CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 0u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).count(), 0u);
  CHECK(!memory_object_exists(static_cast<unsigned>(name)));
  CHECK_EQ(host_gl_error(backend), 0u);
  backend.shut_down(); }

TEST(opengl_backend_software, a_dma_buf_the_host_gl_refuses_as_memory_and_cannot_take_as_an_image_is_refused_with_nothing_left)
{ if (skipped()) return;
  Udmabuf buffer(memory_bytes);
  if (!buffer.made()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  GlHostImportProbe::refuse_memory(OpenGlBackendProbe::import(backend));
  std::uint64_t name = 0u, detail = 0u;
  CHECK(!import_memory(backend, buffer.fd(), memory_bytes,
                       av::SharedImageShape(side, side, dxgi_r8g8b8a8_unorm, row_bytes - 4u), name, detail));
  CHECK(!import_memory(backend, buffer.fd(), memory_bytes, av::SharedImageShape(), name, detail));
  CHECK_EQ(name, 0u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).count(), 0u);
  CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 0u);
  CHECK_EQ(host_gl_error(backend), 0u);
  for (std::uint32_t kind = 0u; kind < 8u; kind++) CHECK_EQ(OpenGlBackendProbe::errors(backend, kind), 0u);
  backend.shut_down(); }

namespace {

constexpr std::uint32_t pairs = threads / 2u;
constexpr std::uint32_t cycles_per_pair = iterations / pairs;
constexpr std::uint32_t memories_per_cycle = 6u;
constexpr std::uint32_t looks_per_import = 400u;

std::atomic<std::uint32_t> faults(0u);

void expect(bool condition, const char *what, std::uint32_t cycle)
{
    if (condition) return;
    if (faults.fetch_add(1u) == 0u) std::fprintf(stderr, "cycle %u: %s\n", cycle, what);
}

class Pair {
public:
    Pair() : first_(nullptr)
    {
        pthread_barrier_init(&gate_, nullptr, 2);
        for (auto &seat : published_)
            for (auto &name : seat) name.store(0u);
    }
    ~Pair() { pthread_barrier_destroy(&gate_); }
    Pair(const Pair &) = delete;
    Pair &operator=(const Pair &) = delete;

    void wait() { pthread_barrier_wait(&gate_); }

    OpenGlBackend                 *first_;
    std::atomic<std::uint64_t>     published_[2][memories_per_cycle];

private:
    pthread_barrier_t gate_;
};

struct Member {
    Pair         *pair;
    std::uint32_t seat;
    std::uint32_t number;
};

void run_cycle(Pair &pair, std::uint32_t seat, std::uint32_t number)
{
    const av::GlDisplay *const display = software().display();
    OpenGlBackend backend(executor_log.opengl());
    if (seat == 0u) {
        pair.first_ = &backend;
        expect(backend.initialize(display, nullptr, nullptr), "the first context opens", number);
    }
    pair.wait();
    if (seat == 1u) expect(backend.initialize(display, nullptr, pair.first_), "the sharing context opens", number);
    pair.wait();
    use_plain_storage(backend);
    unsigned textures[memories_per_cycle * (memories_per_cycle + 1u)] = {};
    std::uint32_t made = 0u;
    std::uint64_t mine[memories_per_cycle] = {};
    std::uint64_t details[memories_per_cycle] = {};
    const std::uint32_t other = 1u - seat;
    for (std::uint32_t at = 0u; at < memories_per_cycle; at++) {
        Memfd memfd(memory_bytes);
        expect(import_memory(backend, memfd.fd(), memory_bytes, av::SharedImageShape(), mine[at], details[at]),
               "memory imports", number);
        pair.published_[seat][at].store(mine[at]);
        for (std::uint32_t look = 0u; look < looks_per_import; look++)
            for (std::uint32_t seen = 0u; seen <= at; seen++) {
                const std::uint64_t theirs = pair.published_[other][seen].load();
                if (theirs != 0u) static_cast<void>(OpenGlBackendProbe::memories(backend).holds(static_cast<std::uint32_t>(theirs)));
            }
        const unsigned own = make_texture(backend);
        textures[made++] = own;
        expect(store_in_memory(backend, own, side, mine[at], 0u), "a texture is placed in an own memory", number);
        for (std::uint32_t seen = 0u; seen <= at; seen++) {
            const std::uint64_t theirs = pair.published_[other][seen].load();
            if (theirs == 0u) continue;
            const unsigned across = make_texture(backend);
            textures[made++] = across;
            static_cast<void>(store_in_memory(backend, across, side, theirs, memory_bytes / 2u));
        }
    }
    pair.wait();
    for (std::uint32_t at = 0u; at < memories_per_cycle; at++) {
        backend.release_object(AV_SHARED_MEMORY, mine[at], details[at]);
        backend.end_batch();
        static_cast<void>(backend.drain(av::GenerousBudget().budget()));
    }
    pair.wait();
    for (std::uint32_t at = 0u; at < made; at++) static_cast<void>(delete_texture(backend, textures[at]));
    expect(Command(av::glproto::kCmd_glFlush).run(backend), "flush", number);
    backend.end_batch();
    static_cast<void>(backend.drain(av::GenerousBudget().budget()));
    pair.wait();
    for (std::uint32_t round = 0u; round < 2u; round++) {
        backend.end_batch();
        expect(backend.drain(av::GenerousBudget().budget()), "the final drain finishes", number);
    }
    expect(OpenGlBackendProbe::memories(backend).count() == 0u, "every memory of the pair is gone", number);
    expect(OpenGlBackendProbe::memories(backend).invariants_hold(), "the tables are sound", number);
    for (std::uint32_t at = 0u; at < memories_per_cycle; at++)
        expect(!memory_object_exists(static_cast<unsigned>(mine[at])), "a retired memory object is deleted", number);
    pair.wait();
    if (seat == 1u) backend.shut_down();
    pair.wait();
    if (seat == 0u) backend.shut_down();
    pair.wait();
}

void *work(void *argument)
{
    const Member &member = *static_cast<Member *>(argument);
    for (std::uint32_t number = 0u; number < cycles_per_pair; number++)
        run_cycle(*member.pair, member.seat, member.number * cycles_per_pair + number);
    return nullptr;
}

}

TEST(opengl_backend_software, open_import_place_retire_drain_and_close_cycles_over_four_pairs_of_threads_sharing_a_context_leave_no_memory_object_under_a_texture)
{ if (skipped() || foreign_memory_refused()) return;
  faults = 0u;
  static Pair rigs[pairs];
  Member members[threads];
  pthread_t workers[threads];
  for (std::uint32_t at = 0u; at < threads; at++) {
      members[at] = {&rigs[at / 2u], at % 2u, at / 2u};
      CHECK_EQ(pthread_create(&workers[at], nullptr, work, &members[at]), 0);
  }
  for (pthread_t &worker : workers) CHECK_EQ(pthread_join(worker, nullptr), 0);
  CHECK_EQ(faults.load(), 0u); }

namespace {

GLsync (*real_fence)(GLenum, GLbitfield) = nullptr;
void (*real_flush)(void) = nullptr;
unsigned fences_made = 0u;
unsigned flushes_after_fence = 0u;
bool     fenced_since_flush = false;

GLsync counted_fence(GLenum condition, GLbitfield flags)
{
    fences_made++;
    fenced_since_flush = true;
    return real_fence(condition, flags);
}

void counted_flush()
{
    if (fenced_since_flush) flushes_after_fence++;
    fenced_since_flush = false;
    real_flush();
}

void count_fences(OpenGlBackend &backend)
{
    av::glproto::RealGl &gl = OpenGlBackendProbe::writable(backend);
    real_wait = gl.glClientWaitSync;
    real_fence = gl.glFenceSync;
    real_flush = gl.glFlush;
    fences_made = 0u;
    flushes_after_fence = 0u;
    fenced_since_flush = false;
    waits = 0u;
    wait_answer = 0u;
    gl.glClientWaitSync = counted_wait;
    gl.glFenceSync = counted_fence;
    gl.glFlush = counted_flush;
}

}

TEST(opengl_backend_software, a_drain_that_timed_out_is_retried_on_the_same_fence_and_a_new_one_is_made_only_after_new_work)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  count_fences(backend);
  av::MonotonicClock clock;
  wait_answer = 0x911Bu;
  av::TeardownBudget first(clock, 0u);
  CHECK(!backend.drain(first));
  CHECK_EQ(fences_made, 1u);
  CHECK_EQ(flushes_after_fence, 1u);
  av::TeardownBudget again(clock, 0u);
  CHECK(!backend.drain(again));
  CHECK_EQ(fences_made, 1u);
  wait_answer = 0u;
  av::TeardownBudget last(clock, 0u);
  CHECK(backend.drain(last));
  CHECK_EQ(fences_made, 1u);
  CHECK(Command(av::glproto::kCmd_glFlush).run(backend));
  wait_answer = 0x911Bu;
  av::TeardownBudget later(clock, 0u);
  CHECK(!backend.drain(later));
  CHECK_EQ(fences_made, 2u);
  CHECK(Command(av::glproto::kCmd_glFlush).run(backend));
  wait_answer = 0u;
  av::TeardownBudget fresh(clock, 0u);
  CHECK(backend.drain(fresh));
  CHECK_EQ(fences_made, 3u);
  backend.shut_down(); }

namespace {

struct Foreign {
    OpenGlBackend    *backend;
    std::atomic<bool> drained;
    std::atomic<bool> done;
};

void *drain_and_close(void *context)
{
    Foreign &foreign = *static_cast<Foreign *>(context);
    foreign.drained.store(foreign.backend->drain(av::GenerousBudget().budget()));
    foreign.backend->shut_down();
    foreign.done.store(true);
    return nullptr;
}

}

TEST(opengl_backend_software, a_backend_whose_context_cannot_be_made_current_is_not_drained_and_still_leaves_its_group)
{ if (skipped() || foreign_memory_refused()) return;
  av::GlMemoryGroup group;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr, &group));
  Memfd         memfd(memory_bytes);
  std::uint64_t name = 0u, detail = 0u;
  CHECK(import_memory(backend, memfd.fd(), memory_bytes, av::SharedImageShape(), name, detail));
  CHECK_EQ(group.members(), 1u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).count(), 1u);
  OpenGlBackendProbe::gl(backend);
  Foreign foreign = {&backend, true, false};
  pthread_t thread;
  CHECK_EQ(pthread_create(&thread, nullptr, drain_and_close, &foreign), 0);
  CHECK_EQ(pthread_join(thread, nullptr), 0);
  CHECK(foreign.done.load());
  CHECK(!foreign.drained.load());
  CHECK_EQ(group.members(), 0u);
  CHECK_EQ(OpenGlBackendProbe::memories(backend).count(), 0u);
  eglMakeCurrent(eglGetCurrentDisplay(), EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); }

TEST(opengl_backend_software, a_context_left_current_by_a_failed_drain_cannot_be_drained_from_another_thread)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  real_wait = OpenGlBackendProbe::writable(backend).glClientWaitSync;
  wait_answer = 0x911Bu;
  OpenGlBackendProbe::writable(backend).glClientWaitSync = counted_wait;
  CHECK(!backend.drain(av::GenerousBudget().budget()));
  CHECK(eglGetCurrentContext() != EGL_NO_CONTEXT);
  wait_answer = 0u;
  Foreign foreign = {&backend, true, false};
  pthread_t thread;
  CHECK_EQ(pthread_create(&thread, nullptr, drain_and_close, &foreign), 0);
  CHECK_EQ(pthread_join(thread, nullptr), 0);
  CHECK(!foreign.drained.load());
  eglMakeCurrent(eglGetCurrentDisplay(), EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); }

TEST(opengl_backend_software, a_context_let_go_of_after_a_failed_drain_is_drained_and_closed_by_another_thread)
{ if (skipped()) return;
  OpenGlBackend backend(executor_log.opengl());
  CHECK(backend.initialize(software().display(), nullptr, nullptr));
  real_wait = OpenGlBackendProbe::writable(backend).glClientWaitSync;
  wait_answer = 0x911Bu;
  OpenGlBackendProbe::writable(backend).glClientWaitSync = counted_wait;
  CHECK(!backend.drain(av::GenerousBudget().budget()));
  CHECK(eglGetCurrentContext() != EGL_NO_CONTEXT);
  backend.let_go_of_thread();
  CHECK(eglGetCurrentContext() == EGL_NO_CONTEXT);
  wait_answer = 0u;
  Foreign foreign = {&backend, false, false};
  pthread_t thread;
  CHECK_EQ(pthread_create(&thread, nullptr, drain_and_close, &foreign), 0);
  CHECK_EQ(pthread_join(thread, nullptr), 0);
  CHECK(foreign.done.load());
  CHECK(foreign.drained.load()); }

TEST(opengl_backend_software, letting_go_leaves_another_context_current_on_the_thread_alone)
{ if (skipped()) return;
  OpenGlBackend first(executor_log.opengl());
  OpenGlBackend second(executor_log.opengl());
  CHECK(first.initialize(software().display(), nullptr, nullptr));
  CHECK(second.initialize(software().display(), nullptr, nullptr));
  const EGLContext current = eglGetCurrentContext();
  CHECK(current != EGL_NO_CONTEXT);
  first.let_go_of_thread();
  CHECK(eglGetCurrentContext() == current);
  second.let_go_of_thread();
  CHECK(eglGetCurrentContext() == EGL_NO_CONTEXT);
  first.shut_down();
  second.shut_down(); }

namespace {

constexpr std::uint32_t gl_kill_steps = 12u;
constexpr std::uint32_t gl_kill_points = 20u;

struct GlKillScript {
    explicit GlKillScript(OpenGlBackend &backend) : backend_(backend), first_(memory_bytes), second_(memory_bytes) {}

    bool step(std::uint32_t index)
    {
        switch (index) {
        case 0u: return import_memory(backend_, first_.fd(), memory_bytes, av::SharedImageShape(), name_[0], detail_[0]);
        case 1u: texture_[0] = make_texture(backend_); return texture_[0] != 0u;
        case 2u: return store_in_memory(backend_, texture_[0], side, name_[0], 0u);
        case 3u: return Command(av::glproto::kCmd_glFlush).run(backend_);
        case 4u: backend_.end_batch(); return true;
        case 5u: return import_memory(backend_, second_.fd(), memory_bytes, av::SharedImageShape(), name_[1], detail_[1]);
        case 6u: texture_[1] = make_texture(backend_); return texture_[1] != 0u;
        case 7u: return store_in_memory(backend_, texture_[1], side, name_[1], 0u);
        case 8u: return delete_texture(backend_, texture_[0]);
        case 9u: backend_.release_object(AV_SHARED_MEMORY, name_[0], detail_[0]); return true;
        case 10u: return Command(av::glproto::kCmd_glFlush).run(backend_);
        default: backend_.end_batch(); return true;
        }
    }

private:
    OpenGlBackend &backend_;
    Memfd          first_, second_;
    std::uint64_t  name_[2] = {};
    std::uint64_t  detail_[2] = {};
    unsigned       texture_[2] = {};
};

}

TEST(opengl_backend_software, a_backend_killed_after_any_of_its_commands_drains_and_shuts_down_with_nothing_left_tracked)
{ if (skipped() || foreign_memory_refused()) return;
  std::uint32_t seed = 0x2545F491u;
  for (std::uint32_t point = 0u; point < gl_kill_points; point++) {
      seed = seed * 1664525u + 1013904223u;
      const std::uint32_t killed_after = (seed >> 16u) % (gl_kill_steps + 1u);
      OpenGlBackend backend(executor_log.opengl());
      CHECK(backend.initialize(software().display(), nullptr, nullptr));
      {
          GlKillScript script(backend);
          for (std::uint32_t index = 0u; index < killed_after; index++) CHECK(script.step(index));
          CHECK(backend.drain(av::GenerousBudget().budget()));
          std::uint64_t marked = 0u, reached = 0u;
          backend.gpu_progress(marked, reached);
          CHECK_EQ(reached, marked);
          backend.shut_down();
      }
      CHECK_EQ(OpenGlBackendProbe::memories(backend).count(), 0u);
      CHECK_EQ(OpenGlBackendProbe::images(backend).count(), 0u);
      backend.shut_down();
  } }

namespace {

struct GatedCreate {
    const av::GlDisplay *display;
    bool                 made;
};

void *create_and_close(void *held)
{
    auto *const create = static_cast<GatedCreate *>(held);
    OpenGlBackend backend(executor_log.opengl());
    create->made = backend.initialize(create->display, nullptr, nullptr);
    backend.shut_down();
    return nullptr;
}

}

TEST(opengl_backend_software, a_context_create_waits_for_the_gpus_lifecycle_gate_and_is_refused_when_its_holder_stays_inside)
{ if (skipped()) return;
  constexpr std::uint64_t wait_ns = 100000000u;
  static av::ObjectStorage<av::HostLifecycleGate> gate_storage;
  CHECK_STATUS(gate_storage.construct(wait_ns), av::Status::ok);
  av::HostLifecycleGate &gate = gate_storage.object();
  static av::ObjectStorage<av::GlDisplay> display_storage;
  CHECK_STATUS(display_storage.construct(), av::Status::ok);
  av::GlDisplay &display = display_storage.object();
  CHECK(display.open(software().uuid(), gate));
  CHECK(display.lifecycle() == &gate);
  const std::uint64_t entered = gate.entries();
  CHECK(gate.enter());
  GatedCreate refused{&display, true};
  pthread_t   thread;
  CHECK_EQ(pthread_create(&thread, nullptr, create_and_close, &refused), 0);
  CHECK_EQ(pthread_join(thread, nullptr), 0);
  CHECK(!refused.made);
  CHECK_EQ(gate.refusals(), 1u);
  gate.leave();
  CHECK_EQ(gate.entries(), entered + 1u);
  // Two creates at once each wait out the other's create and destroy, which a loaded machine can stretch
  // past the 100 ms the refusal above waits, so they go through a gate that waits long enough.
  constexpr std::uint64_t patient_ns = 30000000000u;
  static av::ObjectStorage<av::HostLifecycleGate> patient_storage;
  CHECK_STATUS(patient_storage.construct(patient_ns), av::Status::ok);
  av::HostLifecycleGate &patient = patient_storage.object();
  static av::ObjectStorage<av::GlDisplay> shared_storage;
  CHECK_STATUS(shared_storage.construct(), av::Status::ok);
  av::GlDisplay &shared = shared_storage.object();
  CHECK(shared.open(software().uuid(), patient));
  const std::uint64_t waited = patient.entries();
  GatedCreate pair[2] = {{&shared, false}, {&shared, false}};
  pthread_t   creators[2];
  for (std::uint32_t at = 0u; at < 2u; at++)
      CHECK_EQ(pthread_create(&creators[at], nullptr, create_and_close, &pair[at]), 0);
  for (pthread_t creator : creators) CHECK_EQ(pthread_join(creator, nullptr), 0);
  CHECK(pair[0].made);
  CHECK(pair[1].made);
  CHECK_EQ(patient.entries(), waited + 4u);
  CHECK_EQ(patient.refusals(), 0u);
  CHECK_EQ(gate.refusals(), 1u); }
