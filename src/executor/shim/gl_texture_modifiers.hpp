#ifndef AV_GL_TEXTURE_MODIFIERS_HPP
#define AV_GL_TEXTURE_MODIFIERS_HPP

#include <stdint.h>

namespace av {

// The DRM format modifiers an EGL display imports a dma-buf with as the storage of a GL_TEXTURE_2D, for each format
// a shared image reaches the GL in: what EGL_EXT_image_dma_buf_import_modifiers lists without external_only.
class GlTextureModifiers {
public:
    using Query = unsigned (*)(void *, int, int, uint64_t *, unsigned *, int *);

    static constexpr uint32_t most_modifiers = 64u;

    GlTextureModifiers();

    void     learn(void *display, Query query);
    void     forget();
    bool     any() const;
    bool     takes(uint32_t dxgi_format, uint64_t modifier) const;
    uint32_t common(uint32_t dxgi_format, const uint64_t *offered, uint32_t count, uint64_t *kept) const;

private:
    struct Listed {
        uint32_t fourcc_;
        uint32_t count_;
        uint64_t modifiers_[most_modifiers];
    };

    static constexpr uint32_t formats = 2u;

    void          learn_format(Listed &listed, void *display, Query query);
    const Listed *listed_for(uint32_t dxgi_format) const;

    Listed formats_[formats];
};

}

#endif
