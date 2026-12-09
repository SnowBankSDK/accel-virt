#ifndef AV_GL_DMA_BUF_IMAGES_HPP
#define AV_GL_DMA_BUF_IMAGES_HPP

#include "core/support/keyed_slots.hpp"
#include "device/shim/posix_lock.hpp"
#include "executor/shim/egl_extensions.hpp"
#include "executor/shim/gl_extensions.hpp"

#include <stdint.h>

namespace av {

class BlockSource;
class GlContext;
class SharedImageShape;

struct GlDmaBufImagesProbe;

class GlDmaBufImages {
public:
    explicit GlDmaBufImages(BlockSource &blocks);
    GlDmaBufImages(const GlDmaBufImages &) = delete;
    GlDmaBufImages &operator=(const GlDmaBufImages &) = delete;

    void configure(GlContext &context);
    void give_back();
    bool imports_images() const;

    [[nodiscard]] bool import(uint32_t memory, int fd, const SharedImageShape &shape);
    bool               covers(uint32_t memory, uint32_t width, uint32_t height, uint32_t internal_format) const;
    [[nodiscard]] bool bind(uint32_t texture, uint32_t memory);
    void               forget(uint32_t memory);

    uint32_t count() const;

private:
    friend struct GlDmaBufImagesProbe;

    bool learn_rows();
    bool takes_rows(uint32_t fourcc) const;
    bool imports_rows(uint32_t fourcc) const;

    struct Image {
        void    *image_;
        uint32_t width_;
        uint32_t height_;
        uint32_t internal_format_;
    };

    void *(*create_image_)(void *, void *, unsigned, void *, const int *);
    unsigned (*destroy_image_)(void *, void *);
    void (*target_storage_)(unsigned, void *, const int *);
    unsigned (*query_modifiers_)(void *, int, int, uint64_t *, unsigned *, int *);
    EglExtensions                egl_;
    GlExtensions                 gl_;
    mutable PosixLock            lock_;
    KeyedSlots<uint32_t, Image>  images_;
    void                        *display_;
    bool                         abgr_rows_;
    bool                         argb_rows_;
};

}

#endif
