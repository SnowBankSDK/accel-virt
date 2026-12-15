#include "executor/shim/widened_rgb_storage.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/d3d_headers.hpp"

namespace av {

namespace {

constexpr uint32_t typeless = DXGI_FORMAT_R32G32B32_TYPELESS;
constexpr uint32_t first_kind = DXGI_FORMAT_R32G32B32_FLOAT;
constexpr uint32_t fourth_channel = DXGI_FORMAT_R32G32B32_FLOAT - DXGI_FORMAT_R32G32B32A32_FLOAT;
constexpr UINT     mipped = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_MIP;
constexpr UINT     buffer_uses = D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER |
                                 D3D11_FORMAT_SUPPORT_IA_INDEX_BUFFER | D3D11_FORMAT_SUPPORT_SO_BUFFER;
// A stored texture is not what a display or a video processor takes.
constexpr UINT     not_stored = D3D11_FORMAT_SUPPORT_DISPLAY | D3D11_FORMAT_SUPPORT_BACK_BUFFER_CAST |
                                D3D11_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT | D3D11_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT |
                                D3D11_FORMAT_SUPPORT_DECODER_OUTPUT | D3D11_FORMAT_SUPPORT_VIDEO_ENCODER;

}

WidenedRgbStorage::WidenedRgbStorage() : widened_{}, wide_support_{}
{
    AV_SCOPE("WidenedRgbStorage::WidenedRgbStorage");
}

void WidenedRgbStorage::measure(ID3D11Device &device)
{
    AV_SCOPE("WidenedRgbStorage::measure");
    for (uint32_t kind = 0u; kind < kinds; kind++) {
        UINT host = 0u, wide = 0u;
        if (FAILED(device.CheckFormatSupport(static_cast<DXGI_FORMAT>(first_kind + kind), &host))) host = 0u;
        if (FAILED(device.CheckFormatSupport(static_cast<DXGI_FORMAT>(first_kind + kind - fourth_channel), &wide)))
            wide = 0u;
        wide_support_[kind] = wide & ~(buffer_uses | not_stored);
        widened_[kind] = (host & mipped) != mipped && (wide & mipped) == mipped;
    }
}

uint32_t WidenedRgbStorage::stored(uint32_t format) const
{
    AV_SCOPE("WidenedRgbStorage::stored");
    bool widened = false;
    // A typeless texture is viewed as any of the three, so it is stored as the one the host lacks is.
    for (uint32_t kind = 0u; kind < kinds; kind++)
        if (widened_[kind] && (format == typeless || format == first_kind + kind)) widened = true;
    return widened ? format - fourth_channel : format;
}

uint32_t WidenedRgbStorage::support(uint32_t format, uint32_t host) const
{
    AV_SCOPE("WidenedRgbStorage::support");
    if (format < first_kind || format >= first_kind + kinds || !widened_[format - first_kind]) return host;
    return (host & buffer_uses) | wide_support_[format - first_kind];
}

}
