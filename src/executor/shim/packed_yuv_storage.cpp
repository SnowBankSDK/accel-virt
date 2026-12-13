#include "executor/shim/packed_yuv_storage.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/d3d_headers.hpp"

namespace av {

namespace {

constexpr UINT stored_uses =
    D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;

}

PackedYuvStorage::PackedYuvStorage(ID3D11Device &device) : host_support_(0u), stored_support_(0u)
{
    AV_SCOPE("PackedYuvStorage::PackedYuvStorage");
    UINT host = 0u, stored = 0u;
    if (SUCCEEDED(device.CheckFormatSupport(DXGI_FORMAT_YUY2, &host))) host_support_ = host;
    if (SUCCEEDED(device.CheckFormatSupport(DXGI_FORMAT_R8G8B8A8_UNORM, &stored))) stored_support_ = stored & stored_uses;
}

uint32_t PackedYuvStorage::support() const
{
    AV_SCOPE("PackedYuvStorage::support");
    return (host_support_ & D3D11_FORMAT_SUPPORT_TEXTURE2D) != 0u ? host_support_ : stored_support_;
}

bool PackedYuvStorage::store(D3D11_TEXTURE2D_DESC &texture) const
{
    AV_SCOPE("PackedYuvStorage::store");
    if (texture.Format != DXGI_FORMAT_YUY2 || (host_support_ & D3D11_FORMAT_SUPPORT_TEXTURE2D) != 0u) return false;
    // Half of an odd width or of a smaller level is not a whole pair; Direct3D refuses both of a YUY2 texture.
    if ((texture.Width & 1u) != 0u || texture.MipLevels != 1u) return false;
    texture.Width /= 2u;
    texture.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    return true;
}

}
