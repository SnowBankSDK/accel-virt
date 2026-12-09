#include "executor/opengl/gl_context_attributes.hpp"
#include "executor/opengl/gl_lent_memory_probe.hpp"
#include "executor/shim/gl_context.hpp"
#include "executor/shim/gl_host_import.hpp"
#include "harness/executor/mock_memory_exporter.hpp"
#include "harness/executor/software_gl.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstdio>
#include <stdlib.h>
#include <unistd.h>

#include <EGL/egl.h>

namespace av {

// llvmpipe gives the probe a context and its error state; the memory object entry points are a driver's that takes
// or refuses what reaches it, a refusal raising a real GL error the import reads as the driver's answer.
struct GlHostImportProbe {
    using Enable = void(APIENTRY *)(GLenum);

    static bool          takes;
    static std::uint32_t made;
    static std::uint32_t imports;
    static std::uint32_t deleted;
    static GLuint64      size;
    static Enable        enable;

    static void APIENTRY create(GLsizei count, GLuint *names)
    {
        for (GLsizei index = 0; index < count; index++) names[index] = ++made;
    }
    static void APIENTRY parameter(GLuint, GLenum, const GLint *) {}
    static void APIENTRY import_fd(GLuint, GLuint64 bytes, GLenum, GLint fd)
    {
        imports++;
        size = bytes;
        if (takes) ::close(fd);
        else enable(0u);
    }
    static void APIENTRY remove(GLsizei count, const GLuint *) { deleted += static_cast<std::uint32_t>(count); }

    static void answer(GlHostImport &import, bool taking)
    {
        takes = taking;
        made = imports = deleted = 0u;
        size = 0u;
        enable = reinterpret_cast<Enable>(eglGetProcAddress("glEnable"));
        import.create_memory_objects_ = create;
        import.memory_parameter_ = parameter;
        import.import_memory_fd_ = import_fd;
        import.delete_memory_objects_ = remove;
        import.memory_ = true;
    }
    static void import_nothing(GlHostImport &import) { import.memory_ = false; }
};

bool                     GlHostImportProbe::takes = false;
std::uint32_t            GlHostImportProbe::made = 0u;
std::uint32_t            GlHostImportProbe::imports = 0u;
std::uint32_t            GlHostImportProbe::deleted = 0u;
GLuint64                 GlHostImportProbe::size = 0u;
GlHostImportProbe::Enable GlHostImportProbe::enable = nullptr;

}

using av::GlHostImportProbe;
using av::GlLentMemoryProbe;
using av::MockMemoryExporter;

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
    static av::SoftwareGl display;
    return display;
}

constexpr std::uint32_t visible = MockMemoryExporter::host_visible | MockMemoryExporter::host_coherent;

class Rig {
public:
    Rig() : context_(), import_(), exporter_(), opened_(false)
    {
        if (!software().usable()) {
            std::fprintf(stderr, "no llvmpipe EGL device: lent memory probe tests skipped\n");
            return;
        }
        opened_ = context_.open(*software().display(), av::GlContextAttributes(nullptr), nullptr);
        CHECK(opened_);
        if (opened_) import_.configure(context_);
    }
    ~Rig() { context_.close(); }

    bool                opened() const { return opened_; }
    av::GlHostImport   &import() { return import_; }
    MockMemoryExporter &exporter() { return exporter_; }

private:
    av::GlContext      context_;
    av::GlHostImport   import_;
    MockMemoryExporter exporter_;
    bool               opened_;
};

}

TEST(gl_lent_memory_probe, a_gl_that_takes_a_block_of_a_lent_type_takes_lent_memory_and_the_probe_keeps_nothing)
{ Rig rig;
  if (!rig.opened()) return;
  rig.exporter().add_type(MockMemoryExporter::device_local, true);
  const std::uint32_t lent = rig.exporter().add_type(visible, true);
  GlHostImportProbe::answer(rig.import(), true);
  GlLentMemoryProbe probe(rig.exporter(), 1u << lent);
  CHECK(probe.taken_by(rig.import()));
  CHECK_EQ(rig.exporter().allocations(), 1u);
  CHECK_EQ(rig.exporter().last_type(), lent);
  CHECK_EQ(rig.exporter().misuses(), 0u);
  CHECK_EQ(GlHostImportProbe::imports, 1u);
  CHECK_EQ(GlHostImportProbe::size, GLuint64{rig.exporter().last_size()});
  CHECK_EQ(GlHostImportProbe::deleted, 1u);
  CHECK_EQ(rig.exporter().live(), 0u);
  CHECK_EQ(rig.exporter().frees(), 1u); }

TEST(gl_lent_memory_probe, a_gl_that_refuses_the_block_takes_no_lent_memory_and_the_probe_keeps_nothing)
{ Rig rig;
  if (!rig.opened()) return;
  const std::uint32_t lent = rig.exporter().add_type(visible, true);
  GlHostImportProbe::answer(rig.import(), false);
  GlLentMemoryProbe probe(rig.exporter(), 1u << lent);
  CHECK(!probe.taken_by(rig.import()));
  CHECK_EQ(GlHostImportProbe::imports, 1u);
  CHECK_EQ(GlHostImportProbe::deleted, 1u);
  CHECK_EQ(rig.exporter().live(), 0u);
  CHECK_EQ(rig.exporter().frees(), 1u); }

TEST(gl_lent_memory_probe, a_gl_with_no_memory_object_import_is_asked_nothing_and_no_memory_is_made)
{ Rig rig;
  if (!rig.opened()) return;
  const std::uint32_t lent = rig.exporter().add_type(visible, true);
  GlHostImportProbe::answer(rig.import(), true);
  GlHostImportProbe::import_nothing(rig.import());
  GlLentMemoryProbe probe(rig.exporter(), 1u << lent);
  CHECK(!probe.taken_by(rig.import()));
  CHECK_EQ(rig.exporter().attempts(), 0u);
  CHECK_EQ(GlHostImportProbe::imports, 0u); }

TEST(gl_lent_memory_probe, a_type_the_exporter_cannot_make_gives_way_to_the_next_and_with_none_made_nothing_is_lent)
{ Rig rig;
  if (!rig.opened()) return;
  const std::uint32_t first = rig.exporter().add_type(visible, true);
  const std::uint32_t second = rig.exporter().add_type(visible | MockMemoryExporter::host_cached, true);
  const std::uint32_t both = (1u << first) | (1u << second);
  GlHostImportProbe::answer(rig.import(), true);
  rig.exporter().fail_allocations(1u);
  GlLentMemoryProbe probe(rig.exporter(), both);
  CHECK(probe.taken_by(rig.import()));
  CHECK_EQ(rig.exporter().attempts(), 2u);
  CHECK_EQ(rig.exporter().last_type(), second);
  CHECK_EQ(GlHostImportProbe::imports, 1u);
  rig.exporter().fail_allocations(2u);
  CHECK(!probe.taken_by(rig.import()));
  CHECK_EQ(rig.exporter().attempts(), 4u);
  CHECK_EQ(GlHostImportProbe::imports, 1u);
  GlLentMemoryProbe none(rig.exporter(), 0u);
  CHECK(!none.taken_by(rig.import()));
  CHECK_EQ(rig.exporter().attempts(), 4u);
  CHECK_EQ(rig.exporter().live(), 0u); }
