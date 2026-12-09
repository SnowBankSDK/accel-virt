#include "executor/shim/gl_dma_buf_images.hpp"

#include "core/platform/thread_lock_hold.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/egl_entry_gate.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/shim/gl_context.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>

namespace av {

namespace {

constexpr uint32_t dxgi_r8g8b8a8_unorm = 28u;
constexpr uint32_t dxgi_r8g8b8a8_unorm_srgb = 29u;
constexpr uint32_t dxgi_b8g8r8a8_unorm = 87u;
constexpr uint32_t dxgi_b8g8r8a8_unorm_srgb = 91u;
constexpr uint32_t drm_format_abgr8888 = 0x34324241u;
constexpr uint32_t drm_format_argb8888 = 0x34325241u;
constexpr uint32_t gl_rgba8 = 0x8058u;
constexpr uint32_t gl_srgb8_alpha8 = 0x8C43u;
constexpr uint32_t drm_format_mod_linear_low = 0u;
constexpr uint32_t drm_format_mod_linear_high = 0u;
constexpr uint64_t drm_format_mod_linear = 0u;
constexpr int      most_modifiers = 128;
constexpr uint32_t texel_bytes = 4u;

uint32_t fourcc_of(uint32_t dxgi)
{
    AV_SCOPE("fourcc_of");
    if (dxgi == dxgi_r8g8b8a8_unorm || dxgi == dxgi_r8g8b8a8_unorm_srgb) return drm_format_abgr8888;
    if (dxgi == dxgi_b8g8r8a8_unorm || dxgi == dxgi_b8g8r8a8_unorm_srgb) return drm_format_argb8888;
    return 0u;
}

}

GlDmaBufImages::GlDmaBufImages(BlockSource &blocks)
    : create_image_(nullptr), destroy_image_(nullptr), target_storage_(nullptr), query_modifiers_(nullptr), egl_(),
      gl_(), lock_(), images_(blocks, Pool::paged), display_(nullptr), abgr_rows_(false), argb_rows_(false)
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
    query_modifiers_ = reinterpret_cast<unsigned (*)(void *, int, int, uint64_t *, unsigned *, int *)>(
        eglGetProcAddress("eglQueryDmaBufModifiersEXT"));
    if (create_image_ != nullptr && destroy_image_ != nullptr && target_storage_ != nullptr &&
        query_modifiers_ != nullptr) {
        display_ = display;
        if (learn_rows()) return;
    }
    give_back();
}

bool GlDmaBufImages::learn_rows()
{
    AV_SCOPE("GlDmaBufImages::learn_rows");
    abgr_rows_ = takes_rows(drm_format_abgr8888);
    argb_rows_ = takes_rows(drm_format_argb8888);
    return abgr_rows_ || argb_rows_;
}

// A driver may take a format's linear rows only as an external texture: that is the external_only answer of
// EGL_EXT_image_dma_buf_import_modifiers, which NVIDIA 620 gives for LINEAR in every RGBA format. Its GL still binds
// such an image as a 2D texture's storage without an error and lays what it writes out in its own tiling over the
// rows, so a Direct3D texture read the GL's writes scrambled; only rows the driver lists for every target are taken.
bool GlDmaBufImages::takes_rows(uint32_t fourcc) const
{
    AV_SCOPE("GlDmaBufImages::takes_rows");
    uint64_t modifiers[most_modifiers] = {};
    unsigned external[most_modifiers] = {};
    int      listed = 0;
    if (query_modifiers_(display_, static_cast<int>(fourcc), most_modifiers, modifiers, external, &listed) == 0u)
        return false;
    for (int at = 0; at < listed && at < most_modifiers; at++)
        if (modifiers[at] == drm_format_mod_linear) return external[at] == 0u;
    return false;
}

bool GlDmaBufImages::imports_rows(uint32_t fourcc) const
{
    AV_SCOPE("GlDmaBufImages::imports_rows");
    return (fourcc == drm_format_abgr8888 && abgr_rows_) || (fourcc == drm_format_argb8888 && argb_rows_);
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
    query_modifiers_ = nullptr;
    abgr_rows_ = false;
    argb_rows_ = false;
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
    const uint32_t fourcc = fourcc_of(shape.format());
    if (display_ == nullptr || fd < 0 || memory == 0u || !shape.described() || !imports_rows(fourcc) ||
        shape.pitch() < shape.width() * texel_bytes || images_.find(memory) != nullptr)
        return false;
    const int attributes[] = {
        EGL_WIDTH,                         static_cast<int>(shape.width()),
        EGL_HEIGHT,                        static_cast<int>(shape.height()),
        EGL_LINUX_DRM_FOURCC_EXT,          static_cast<int>(fourcc),
        EGL_DMA_BUF_PLANE0_FD_EXT,         fd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT,     0,
        EGL_DMA_BUF_PLANE0_PITCH_EXT,      static_cast<int>(shape.pitch()),
        EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, static_cast<int>(drm_format_mod_linear_low),
        EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, static_cast<int>(drm_format_mod_linear_high),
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
