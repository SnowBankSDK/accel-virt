#include "executor/shim/widened_texture.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/d3d_headers.hpp"

namespace av {

namespace {

constexpr GUID     widened_tag = {0x8a41c6e2, 0x3b7d, 0x4c95, {0xa1, 0x5e, 0x27, 0xd0, 0x6b, 0xf3, 0x94, 0x1c}};
constexpr uint32_t a_fourth_channel = 4u;
constexpr uint32_t first_told = DXGI_FORMAT_R32G32B32_TYPELESS;
constexpr uint32_t last_told = DXGI_FORMAT_R32G32B32_SINT;
constexpr uint32_t fourth_channel = DXGI_FORMAT_R32G32B32_TYPELESS - DXGI_FORMAT_R32G32B32A32_TYPELESS;
constexpr uint32_t one_whole = 1u;
constexpr uint32_t one_float = 0x3f800000u;

}

WidenedTexture::WidenedTexture(ID3D11Resource *texture) : texture_(texture), widened_(false)
{
    AV_SCOPE("WidenedTexture::WidenedTexture");
    UINT     size = sizeof(uint32_t);
    uint32_t read = 0u;
    widened_ = texture != nullptr && SUCCEEDED(texture->GetPrivateData(widened_tag, &size, &read)) &&
               size == sizeof read && read == a_fourth_channel;
}

bool WidenedTexture::widen()
{
    AV_SCOPE("WidenedTexture::widen");
    if (texture_ == nullptr || FAILED(texture_->SetPrivateData(widened_tag, sizeof a_fourth_channel, &a_fourth_channel)))
        return false;
    widened_ = true;
    return true;
}

bool WidenedTexture::widened() const
{
    AV_SCOPE("WidenedTexture::widened");
    return widened_;
}

uint32_t WidenedTexture::told(uint32_t stored_format) const
{
    AV_SCOPE("WidenedTexture::told");
    const uint32_t format = stored_format + fourth_channel;
    return widened_ && format >= first_told && format <= last_told ? format : stored_format;
}

uint32_t WidenedTexture::stored(uint32_t told_format) const
{
    AV_SCOPE("WidenedTexture::stored");
    return widened_ && told_format >= first_told && told_format <= last_told ? told_format - fourth_channel : told_format;
}

uint32_t WidenedTexture::fourth(uint32_t told_format) const
{
    AV_SCOPE("WidenedTexture::fourth");
    if (!widened_) return 0u;
    return told_format == DXGI_FORMAT_R32G32B32_UINT || told_format == DXGI_FORMAT_R32G32B32_SINT ? one_whole : one_float;
}

}
