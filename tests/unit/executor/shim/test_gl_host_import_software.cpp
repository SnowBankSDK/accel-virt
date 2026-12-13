#include "core/support/object_storage.hpp"
#include "device/abi/av_executor.h"
#include "executor/opengl/gl_context_attributes.hpp"
#include "executor/sharing/driver_uuids.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "executor/shim/gl_context.hpp"
#include "executor/shim/egl_extensions.hpp"
#include "executor/shim/gl_display.hpp"
#include "executor/shim/gl_extensions.hpp"
#include "executor/shim/gl_host_import.hpp"
#include "executor/shim/gl_renderbuffer_texture.hpp"
#include "executor/shim/gl_shared_buffer.hpp"
#include "harness/executor/payload_of.hpp"
#include "harness/executor/software_gl.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstdio>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#include <EGL/egl.h>

namespace av {

// llvmpipe names its driver and device but takes no semaphore, so the semaphore entry points are a driver's that
// counts what reaches it; the identities are the context's own.
struct GlHostImportProbe {
    static std::uint32_t imports;
    static std::uint32_t made;

    static void APIENTRY gen(GLsizei count, GLuint *names)
    {
        for (GLsizei index = 0; index < count; index++) names[index] = ++made;
    }
    static void APIENTRY import_fd(GLuint, GLenum, GLint fd)
    {
        imports++;
        ::close(fd);
    }
    static void APIENTRY remove(GLsizei, const GLuint *) {}

    static void count_semaphores(GlHostImport &import)
    {
        imports = 0u;
        made = 0u;
        import.gen_semaphores_ = gen;
        import.import_semaphore_fd_ = import_fd;
        import.delete_semaphores_ = remove;
        import.fences_ = true;
    }
    using ImportMemory = void(APIENTRY *)(GLuint, GLuint64, GLenum, GLint);

    static ImportMemory  real_memory;
    static std::uint32_t memory_imports;

    static void APIENTRY counted_memory(GLuint memory, GLuint64 size, GLenum type, GLint fd)
    {
        memory_imports++;
        real_memory(memory, size, type, fd);
    }

    // Every memory object import still reaches llvmpipe, and is counted on its way.
    static void count_memory(GlHostImport &import)
    {
        CHECK(import.import_memory_fd_ != nullptr);
        memory_imports = 0u;
        real_memory = import.import_memory_fd_;
        if (real_memory != nullptr) import.import_memory_fd_ = counted_memory;
    }

    // What a context says of itself, said for it: it takes a dma-buf as memory, and does or does not place a buffer
    // in memory it was handed.
    static void say(GlHostImport &import, bool imports_memory, bool places_buffers)
    {
        import.dma_bufs_ = imports_memory;
        import.buffers_ = places_buffers;
    }
    static std::uint32_t      devices(const GlHostImport &import) { return import.device_count_; }
    static const DriverUuids &device(const GlHostImport &import, std::uint32_t index) { return import.devices_[index]; }
};

struct GlRenderbufferTextureProbe {
    static bool listed(const GlRenderbufferTexture &textures) { return textures.listed_; }
    static void unlist(GlRenderbufferTexture &textures) { textures.listed_ = false; }
};

std::uint32_t GlHostImportProbe::imports = 0u;
std::uint32_t GlHostImportProbe::made = 0u;
GlHostImportProbe::ImportMemory GlHostImportProbe::real_memory = nullptr;
std::uint32_t GlHostImportProbe::memory_imports = 0u;

}

using av::DriverUuids;
using av::GlHostImportProbe;
using av::PayloadOf;

namespace {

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

av::SoftwareGl &software()
{
    static av::ObjectStorage<av::SoftwareGl> display;
    static const av::Status made = display.construct();
    static_cast<void>(made);
    return display.object();
}

constexpr unsigned gl_driver_uuid = 0x9598u;

using GetUnsignedBytev = void (*)(unsigned, unsigned char *);

class Rig {
public:
    Rig() : context_(), import_(), opened_(false)
    {
        if (!software().usable()) {
            std::fprintf(stderr, "no llvmpipe EGL device: software GL tests skipped\n");
            return;
        }
        const av::GlContextAttributes plain(nullptr);
        opened_ = context_.open(*software().display(), plain, nullptr);
        CHECK(opened_);
        if (opened_) import_.configure(context_);
    }
    ~Rig() { context_.close(); }

    bool             opened() const { return opened_; }
    av::GlContext    &context() { return context_; }
    av::GlHostImport &import() { return import_; }

    // What the context reports through EXT_external_objects, asked here without the import's help, with one byte
    // of the driver's or the device's UUID changed when asked: what another driver or another device would say.
    DriverUuids reported(std::uint32_t changed_driver_byte = DriverUuids::bytes,
                         std::uint32_t changed_device_byte = DriverUuids::bytes)
    {
        std::uint8_t driver[DriverUuids::bytes] = {};
        std::uint8_t device[DriverUuids::bytes] = {};
        CHECK(context_.make_current());
        auto *const get = reinterpret_cast<GetUnsignedBytev>(eglGetProcAddress("glGetUnsignedBytevEXT"));
        CHECK(get != nullptr);
        if (get != nullptr) get(gl_driver_uuid, driver);
        for (std::uint32_t index = 0u; index < DriverUuids::bytes; index++) device[index] = software().uuid()[index];
        if (changed_driver_byte < DriverUuids::bytes) driver[changed_driver_byte] ^= 0x5Au;
        if (changed_device_byte < DriverUuids::bytes) device[changed_device_byte] ^= 0x5Au;
        return DriverUuids(driver, device);
    }

private:
    av::GlContext    context_;
    av::GlHostImport import_;
    bool             opened_;
};

int made_file()
{
    const int fd = ::memfd_create("payload", MFD_CLOEXEC);
    CHECK(fd >= 0);
    return fd;
}

constexpr std::uint64_t block_bytes = 4096u;

// What the host's Vulkan says of the GPU's dma-bufs, for as long as a test holds it; the display learns its own
// driver back afterwards.
class Taught {
public:
    explicit Taught(const DriverUuids &dma_buf_driver)
    {
        if (software().usable()) software().learn_dma_buf_driver(dma_buf_driver);
    }
    ~Taught()
    {
        if (software().usable()) software().learn_dma_buf_driver(software().own_driver());
    }
    Taught(const Taught &) = delete;
    Taught &operator=(const Taught &) = delete;
};

}

TEST(gl_host_import_software, learns_the_driver_and_device_its_context_names)
{ Rig rig;
  if (!rig.opened()) return;
  CHECK(GlHostImportProbe::devices(rig.import()) >= 1u);
  const DriverUuids reported = rig.reported();
  CHECK(reported.known());
  CHECK(GlHostImportProbe::device(rig.import(), 0u).same(reported)); }

TEST(gl_host_import_software, a_semaphore_payload_of_another_driver_or_device_never_reaches_the_driver)
{ Rig rig;
  if (!rig.opened()) return;
  GlHostImportProbe::count_semaphores(rig.import());
  const DriverUuids own = rig.reported();
  CHECK(own.known());
  const int shared = made_file();
  const av::OwnedFd held(shared);
  std::uint32_t name = 0u;
  CHECK(!rig.import().import_semaphore(PayloadOf(AV_SHARED_HANDLE_OPAQUE_FD, shared, rig.reported(0u)), name));
  CHECK(!rig.import().import_semaphore(PayloadOf(AV_SHARED_HANDLE_OPAQUE_FD, shared, rig.reported(DriverUuids::bytes, 15u)),
                                       name));
  CHECK(!rig.import().import_semaphore(PayloadOf(AV_SHARED_HANDLE_OPAQUE_FD, shared), name));
  CHECK(!rig.import().import_semaphore(PayloadOf(AV_SHARED_HANDLE_DMA_BUF, shared, own), name));
  CHECK_EQ(GlHostImportProbe::imports, 0u);
  CHECK_EQ(GlHostImportProbe::made, 0u);
  CHECK_EQ(name, 0u);
  CHECK(rig.import().import_semaphore(PayloadOf(AV_SHARED_HANDLE_OPAQUE_FD, shared, own), name));
  CHECK_EQ(GlHostImportProbe::imports, 1u);
  CHECK(name != 0u); }

TEST(gl_host_import_software, a_context_given_back_takes_no_payload)
{ Rig rig;
  if (!rig.opened()) return;
  GlHostImportProbe::count_semaphores(rig.import());
  const DriverUuids own = rig.reported();
  rig.import().give_back();
  CHECK_EQ(GlHostImportProbe::devices(rig.import()), 0u);
  const int shared = made_file();
  const av::OwnedFd held(shared);
  std::uint32_t name = 0u;
  CHECK(!rig.import().import_semaphore(PayloadOf(AV_SHARED_HANDLE_OPAQUE_FD, shared, own), name));
  CHECK_EQ(GlHostImportProbe::imports, 0u); }

TEST(gl_host_import_software, imports_memory_only_where_its_gl_is_the_driver_and_device_whose_opaque_fd_a_dma_buf_is)
{ DriverUuids own, other_driver, other_device;
  { Rig rig;
    if (!rig.opened()) return;
    own = rig.reported();
    other_driver = rig.reported(0u);
    other_device = rig.reported(DriverUuids::bytes, 15u);
    CHECK(own.same(software().own_driver()));
    CHECK(rig.import().imports_memory());
    CHECK(rig.import().places_buffers()); }
  const DriverUuids refused[] = {DriverUuids(), other_driver, other_device};
  for (const DriverUuids &driver : refused) {
      const Taught taught(driver);
      Rig rig;
      CHECK(rig.opened());
      CHECK(!rig.import().imports_memory());
      CHECK(!rig.import().places_buffers());
  }
  Rig back;
  CHECK(back.import().imports_memory()); }

// NVIDIA's GL answers a dma-buf imported as an OPAQUE_FD with GL_OUT_OF_MEMORY, and in a process with no X display
// that refusal leaves its Vulkan driver unable to allocate device-local host-visible memory: no such descriptor may
// reach a GL the host's Vulkan does not name for it.
TEST(gl_host_import_software, a_dma_buf_the_gl_does_not_take_as_its_own_opaque_fd_never_reaches_the_driver)
{ if (!software().usable()) return;
  const int shared = made_file();
  const av::OwnedFd held(shared);
  CHECK_EQ(::ftruncate(shared, static_cast<off_t>(block_bytes)), 0);
  { const Taught taught{DriverUuids()};
    Rig rig;
    if (!rig.opened()) return;
    GlHostImportProbe::count_memory(rig.import());
    std::uint32_t name = 0u;
    CHECK(!rig.import().import_memory(shared, block_bytes, name));
    CHECK(!rig.import().import_dedicated_memory(shared, block_bytes, name));
    CHECK_EQ(GlHostImportProbe::memory_imports, 0u);
    CHECK_EQ(name, 0u); }
  Rig rig;
  if (!rig.opened()) return;
  GlHostImportProbe::count_memory(rig.import());
  std::uint32_t name = 0u;
  if (rig.import().import_memory(shared, block_bytes, name)) rig.import().delete_memory(name);
  CHECK_EQ(GlHostImportProbe::memory_imports, 1u); }

// A name that resolves says nothing of what a context does: Mesa resolves glNamedBufferStorageMemEXT on every
// context. A buffer is placed in handed memory only where the context says it places buffers.
TEST(gl_host_import_software, a_shared_buffer_is_made_only_where_the_context_says_it_places_buffers)
{ if (!software().usable()) return;
  const int shared = made_file();
  const av::OwnedFd held(shared);
  CHECK_EQ(::ftruncate(shared, static_cast<off_t>(block_bytes)), 0);
  Rig rig;
  if (!rig.opened()) return;
  av::GlSharedBuffer buffers;
  buffers.configure(rig.context(), rig.import());
  GlHostImportProbe::count_memory(rig.import());
  GlHostImportProbe::say(rig.import(), true, false);
  CHECK(rig.import().imports_memory());
  CHECK(!buffers.makes_buffers());
  std::uint32_t memory = 0u, buffer = 0u;
  CHECK(!buffers.make(shared, block_bytes, memory, buffer));
  CHECK_EQ(GlHostImportProbe::memory_imports, 0u);
  CHECK_EQ(buffer, 0u);
  GlHostImportProbe::say(rig.import(), true, true);
  CHECK(buffers.makes_buffers());
  GlHostImportProbe::say(rig.import(), false, false);
  CHECK(!buffers.makes_buffers());
  buffers.give_back(); }

// Mesa resolves glEGLImageTargetTexture2DOES on every context too: the texture of a renderbuffer is made only where
// the GL lists OES_EGL_image and its EGL makes images of renderbuffers.
TEST(gl_host_import_software, a_renderbuffer_texture_is_made_only_where_the_gl_and_its_egl_list_the_extensions)
{ if (!software().usable()) return;
  Rig rig;
  if (!rig.opened()) return;
  av::GlRenderbufferTexture textures;
  CHECK(!textures.makes_textures());
  textures.configure(rig.context(), *software().display());
  av::GlExtensions gl;
  gl.configure(rig.context());
  av::EglExtensions egl;
  egl.configure(software().display()->handle());
  const bool listed = gl.lists("GL_OES_EGL_image") && egl.lists("EGL_KHR_gl_renderbuffer_image");
  CHECK_EQ(av::GlRenderbufferTextureProbe::listed(textures), listed);
  CHECK_EQ(textures.makes_textures(), listed);
  av::GlRenderbufferTextureProbe::unlist(textures);
  CHECK(!textures.makes_textures());
  std::uint32_t texture = 0u;
  void         *image = nullptr;
  CHECK(!textures.make(1u, texture, image));
  CHECK_EQ(texture, 0u);
  CHECK(image == nullptr);
  textures.give_back();
  CHECK(!av::GlRenderbufferTextureProbe::listed(textures)); }
