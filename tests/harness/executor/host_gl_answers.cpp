#include "harness/executor/host_gl_answers.hpp"

#include <EGL/egl.h>
#include <unistd.h>

namespace av {

namespace {

constexpr unsigned      dedicated_memory_object = 0x9581u;
constexpr unsigned      handle_type_opaque_fd = 0x9586u;
constexpr std::uint64_t drm_format_mod_linear = 0u;
constexpr int           most_modifiers = 128;

}

HostGlAnswers::HostGlAnswers()
    : create_(reinterpret_cast<void (*)(int, unsigned *)>(eglGetProcAddress("glCreateMemoryObjectsEXT"))),
      parameter_(reinterpret_cast<void (*)(unsigned, unsigned, const int *)>(
          eglGetProcAddress("glMemoryObjectParameterivEXT"))),
      import_(reinterpret_cast<void (*)(unsigned, std::uint64_t, unsigned, int)>(
          eglGetProcAddress("glImportMemoryFdEXT"))),
      delete_(reinterpret_cast<void (*)(int, const unsigned *)>(eglGetProcAddress("glDeleteMemoryObjectsEXT"))),
      error_(reinterpret_cast<unsigned (*)()>(eglGetProcAddress("glGetError"))),
      query_(reinterpret_cast<unsigned (*)(void *, int, int, std::uint64_t *, unsigned *, int *)>(
          eglGetProcAddress("eglQueryDmaBufModifiersEXT")))
{
}

// EXT_external_objects_fd defines one handle type, OPAQUE_FD, a payload exported by a driver with the same UUIDs.
// Mesa takes a dma-buf as one and NVIDIA 620 refuses it, so whether the GL takes the guest's memory is the driver's
// answer for that memory's own descriptor.
bool HostGlAnswers::takes_memory_object(int fd, std::uint64_t bytes) const
{
    if (create_ == nullptr || parameter_ == nullptr || import_ == nullptr || delete_ == nullptr || error_ == nullptr)
        return false;
    while (error_() != 0u) {}
    const int copy = dup(fd);
    unsigned  memory = 0u;
    const int dedicated = 1;
    create_(1, &memory);
    parameter_(memory, dedicated_memory_object, &dedicated);
    import_(memory, bytes, handle_type_opaque_fd, copy);
    const bool taken = error_() == 0u;
    if (!taken) close(copy);
    delete_(1, &memory);
    return taken;
}

// EGL_EXT_image_dma_buf_import_modifiers: a format's LINEAR rows back a 2D texture only where the driver lists them,
// and not as external only; NVIDIA 620 lists them for external textures alone.
bool HostGlAnswers::takes_rows(std::uint32_t fourcc) const
{
    return takes(fourcc, drm_format_mod_linear);
}

// A dma-buf of this format and modifier binds as a 2D texture's storage.
bool HostGlAnswers::takes(std::uint32_t fourcc, std::uint64_t modifier) const
{
    bool external = true;
    return listed(fourcc, modifier, external) && !external;
}

// An image of a format and modifier the driver lists as external only binds to GL_TEXTURE_EXTERNAL_OES alone.
bool HostGlAnswers::external_only(std::uint32_t fourcc, std::uint64_t modifier) const
{
    bool external = false;
    return listed(fourcc, modifier, external) && external;
}

bool HostGlAnswers::listed(std::uint32_t fourcc, std::uint64_t modifier, bool &external) const
{
    void *const   display = eglGetCurrentDisplay();
    std::uint64_t modifiers[most_modifiers] = {};
    unsigned      only[most_modifiers] = {};
    int           count = 0;
    if (query_ == nullptr || display == EGL_NO_DISPLAY ||
        query_(display, static_cast<int>(fourcc), most_modifiers, modifiers, only, &count) == 0u)
        return false;
    for (int at = 0; at < count && at < most_modifiers; at++) {
        if (modifiers[at] != modifier) continue;
        external = only[at] != 0u;
        return true;
    }
    return false;
}

}
