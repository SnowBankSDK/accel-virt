#ifndef AV_GL_DMA_BUF_IMAGES_PROBE_HPP
#define AV_GL_DMA_BUF_IMAGES_PROBE_HPP

#include "executor/shim/gl_dma_buf_images.hpp"

#include <stdint.h>

namespace av {

// Puts a GlDmaBufImages on a fake EGL display as configure puts it on a real one: the entry points it calls and the
// answer the display gives to eglQueryDmaBufModifiersEXT, which each test chooses.
struct GlDmaBufImagesProbe {
    using Create = void *(*)(void *, void *, unsigned, void *, const int *);
    using Destroy = unsigned (*)(void *, void *);
    using Target = void (*)(unsigned, void *, const int *);
    using Modifiers = unsigned (*)(void *, int, int, uint64_t *, unsigned *, int *);

    explicit GlDmaBufImagesProbe(GlDmaBufImages &target);
    bool install(Create create, Destroy destroy, Target target, Modifiers modifiers);
    void uninstall();

    GlDmaBufImages &images;
};

}

#endif
