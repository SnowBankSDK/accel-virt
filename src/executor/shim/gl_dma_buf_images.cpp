#include "executor/shim/gl_dma_buf_images.hpp"

#include "core/platform/thread_lock_hold.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/egl_entry_gate.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/shim/gl_context.hpp"
#include "proto/d3d/dxgi_format.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>

namespace av {

namespace {

constexpr uint32_t gl_rgba8 = 0x8058u;
constexpr uint32_t gl_srgb8_alpha8 = 0x8C43u;
constexpr uint64_t drm_format_mod_linear = 0u;
constexpr uint32_t texel_bytes = 4u;
constexpr uint64_t largest_attribute = 0x7FFFFFFFu;
constexpr uint32_t low_half_bits = 32u;

}

GlDmaBufImages::GlDmaBufImages(BlockSource &blocks)
    : create_image_(nullptr), destroy_image_(nullptr), target_storage_(nullptr), egl_(), gl_(), lock_(),
      images_(blocks, Pool::paged), display_(nullptr), modifiers_()
{
    AV_SCOPE("GlDmaBufImages::GlDmaBufImages");
}

void GlDmaBufImages::configure(GlContext &context)
{
    AV_SCOPE("GlDmaBufImages::configure");
    const EglEntry entered;
    give_back();
    void *const display = context.display();
    if (display == nullptr || !context.make_current()) return;
    egl_.configure(display);
    gl_.configure(context);
    if (!egl_.lists("EGL_KHR_image_base") || !egl_.lists("EGL_EXT_image_dma_buf_import") ||
        !egl_.lists("EGL_EXT_image_dma_buf_import_modifiers") || !gl_.lists("GL_EXT_EGL_image_storage")) {
        egl_.forget();
        return;
    }
    create_image_ = reinterpret_cast<void *(*)(void *, void *, unsigned, void *, const int *)>(
        eglGetProcAddress("eglCreateImageKHR"));
    destroy_image_ = reinterpret_cast<unsigned (*)(void *, void *)>(eglGetProcAddress("eglDestroyImageKHR"));
    target_storage_ = reinterpret_cast<void (*)(unsigned, void *, const int *)>(
        context.resolve("glEGLImageTargetTextureStorageEXT"));
    const auto query =
        reinterpret_cast<GlTextureModifiers::Query>(eglGetProcAddress("eglQueryDmaBufModifiersEXT"));
    if (create_image_ != nullptr && destroy_image_ != nullptr && target_storage_ != nullptr && query != nullptr) {
        display_ = display;
        if (learn_modifiers(query)) return;
    }
    give_back();
}

bool GlDmaBufImages::learn_modifiers(GlTextureModifiers::Query query)
{
    AV_SCOPE("GlDmaBufImages::learn_modifiers");
    modifiers_.learn(display_, query);
    return modifiers_.any();
}

void GlDmaBufImages::give_back()
{
    AV_SCOPE("GlDmaBufImages::give_back");
    const EglEntry entered;
    const ThreadLockHold locked(lock_);
    if (display_ != nullptr)
        images_.erase_if([this](uint32_t, const Image &held) {
            destroy_image_(display_, held.image_);
            return true;
        });
    images_.clear();
    egl_.forget();
    display_ = nullptr;
    create_image_ = nullptr;
    destroy_image_ = nullptr;
    target_storage_ = nullptr;
    modifiers_.forget();
}

bool GlDmaBufImages::imports_images() const
{
    AV_SCOPE("GlDmaBufImages::imports_images");
    return display_ != nullptr;
}

bool GlDmaBufImages::import(uint32_t memory, int fd, const SharedImageShape &shape)
{
    AV_SCOPE("GlDmaBufImages::import");
    const EglEntry entered;
    const ThreadLockHold locked(lock_);
    const uint64_t modifier = shape.modifier();
    if (display_ == nullptr || fd < 0 || memory == 0u || !shape.described() ||
        !modifiers_.takes(shape.format(), modifier) || shape.width() > largest_attribute ||
        shape.height() > largest_attribute || shape.pitch() > largest_attribute ||
        shape.offset() > largest_attribute || images_.find(memory) != nullptr)
        return false;
    if (modifier == drm_format_mod_linear && shape.pitch() < shape.width() * texel_bytes) return false;
    // The image is laid out as the share says: a tiled layout read as rows, or rows read from the wrong place, is
    // another image to the GL.
    const int attributes[] = {
        EGL_WIDTH,                         static_cast<int>(shape.width()),
        EGL_HEIGHT,                        static_cast<int>(shape.height()),
        EGL_LINUX_DRM_FOURCC_EXT,          static_cast<int>(DxgiFormat(shape.format()).drm_fourcc()),
        EGL_DMA_BUF_PLANE0_FD_EXT,         fd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT,     static_cast<int>(shape.offset()),
        EGL_DMA_BUF_PLANE0_PITCH_EXT,      static_cast<int>(shape.pitch()),
        EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, static_cast<int>(static_cast<uint32_t>(modifier)),
        EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, static_cast<int>(static_cast<uint32_t>(modifier >> low_half_bits)),
        EGL_NONE,
    };
    void *const image = create_image_(display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attributes);
    if (image == nullptr) return false;
    uint32_t     slot = 0u;
    const Status held = images_.insert(memory, Image{image, shape.width(), shape.height(), gl_rgba8}, slot);
    if (held == Status::ok) return true;
    destroy_image_(display_, image);
    return false;
}

bool GlDmaBufImages::covers(uint32_t memory, uint32_t width, uint32_t height, uint32_t internal_format) const
{
    AV_SCOPE("GlDmaBufImages::covers");
    const ThreadLockHold locked(lock_);
    const Image *const held = images_.find(memory);
    return held != nullptr && held->width_ == width && held->height_ == height &&
           (held->internal_format_ == internal_format || internal_format == gl_srgb8_alpha8);
}

bool GlDmaBufImages::bind(uint32_t texture, uint32_t memory)
{
    AV_SCOPE("GlDmaBufImages::bind");
    const ThreadLockHold locked(lock_);
    const Image *const held = images_.find(memory);
    if (held == nullptr || display_ == nullptr) return false;
    target_storage_(texture, held->image_, nullptr);
    return true;
}

void GlDmaBufImages::forget(uint32_t memory)
{
    AV_SCOPE("GlDmaBufImages::forget");
    const EglEntry entered;
    const ThreadLockHold locked(lock_);
    Image held{};
    if (!images_.take(memory, held)) return;
    destroy_image_(display_, held.image_);
}

uint32_t GlDmaBufImages::count() const
{
    AV_SCOPE("GlDmaBufImages::count");
    const ThreadLockHold locked(lock_);
    return images_.count();
}

}
