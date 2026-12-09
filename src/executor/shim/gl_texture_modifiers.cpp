#include "executor/shim/gl_texture_modifiers.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/d3d/dxgi_format.hpp"

namespace av {

namespace {
constexpr uint32_t drm_format_abgr8888 = 0x34324241u;
constexpr uint32_t drm_format_argb8888 = 0x34325241u;

}

GlTextureModifiers::GlTextureModifiers()
    : formats_{{drm_format_abgr8888, 0u, {}}, {drm_format_argb8888, 0u, {}}}
{
    AV_SCOPE("GlTextureModifiers::GlTextureModifiers");
}

void GlTextureModifiers::learn(void *display, Query query)
{
    AV_SCOPE("GlTextureModifiers::learn");
    for (Listed &listed : formats_) learn_format(listed, display, query);
}

// NVIDIA 620 lists LINEAR in every RGBA format as external_only. Its GL still binds such an image as a 2D texture's
// storage without an error and lays what it writes out in its own tiling over the rows, so a consumer of the
// memory read the GL's writes scrambled: only a modifier the display takes for every target is kept.
void GlTextureModifiers::learn_format(Listed &listed, void *display, Query query)
{
    AV_SCOPE("GlTextureModifiers::learn_format");
    listed.count_ = 0u;
    uint64_t modifiers[most_modifiers] = {};
    unsigned external[most_modifiers] = {};
    int      found = 0;
    if (display == nullptr || query == nullptr ||
        query(display, static_cast<int>(listed.fourcc_), static_cast<int>(most_modifiers), modifiers, external,
              &found) == 0u)
        return;
    for (int at = 0; at < found && at < static_cast<int>(most_modifiers); at++)
        if (external[at] == 0u) listed.modifiers_[listed.count_++] = modifiers[at];
}

void GlTextureModifiers::forget()
{
    AV_SCOPE("GlTextureModifiers::forget");
    for (Listed &listed : formats_) listed.count_ = 0u;
}

bool GlTextureModifiers::any() const
{
    AV_SCOPE("GlTextureModifiers::any");
    for (const Listed &listed : formats_)
        if (listed.count_ != 0u) return true;
    return false;
}

bool GlTextureModifiers::takes(uint32_t dxgi_format, uint64_t modifier) const
{
    AV_SCOPE("GlTextureModifiers::takes");
    const Listed *const listed = listed_for(dxgi_format);
    if (listed == nullptr) return false;
    for (uint32_t at = 0u; at < listed->count_; at++)
        if (listed->modifiers_[at] == modifier) return true;
    return false;
}

// The offered modifiers this display also takes, in the order offered: an exporter that lays an image out by one of
// them makes an image the GL reads as it is.
uint32_t GlTextureModifiers::common(uint32_t dxgi_format, const uint64_t *offered, uint32_t count,
                                    uint64_t *kept) const
{
    AV_SCOPE("GlTextureModifiers::common");
    uint32_t shared = 0u;
    for (uint32_t at = 0u; offered != nullptr && kept != nullptr && at < count; at++)
        if (takes(dxgi_format, offered[at])) kept[shared++] = offered[at];
    return shared;
}

const GlTextureModifiers::Listed *GlTextureModifiers::listed_for(uint32_t dxgi_format) const
{
    AV_SCOPE("GlTextureModifiers::listed_for");
    const DxgiFormat format(dxgi_format);
    if (!format.known()) return nullptr;
    const uint32_t fourcc = format.drm_fourcc();
    for (const Listed &listed : formats_)
        if (listed.fourcc_ == fourcc && fourcc != 0u) return &listed;
    return nullptr;
}

}
