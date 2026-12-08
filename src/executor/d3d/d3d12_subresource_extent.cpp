#include "executor/d3d/d3d12_subresource_extent.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "proto/d3d/dxgi_format.hpp"
#include "proto/d3d/dxgi_format_layout.hpp"
#include "proto/resources/mip_extent.hpp"
#include "proto/resources/subresource_layout.hpp"

namespace av {

namespace {

constexpr uint32_t first_video_format = 103u;

uint64_t rounded(uint64_t edge, uint32_t block)
{
    AV_SCOPE("rounded");
    return (edge + block - 1u) / block * block;
}

}

D3d12SubresourceExtent::D3d12SubresourceExtent(const D3D12_RESOURCE_DESC &desc, uint32_t subresource)
    : whole_{}, block_width_(1u), block_height_(1u), plane_(0u), known_(false)
{
    AV_SCOPE("D3d12SubresourceExtent::D3d12SubresourceExtent");
    if (desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER || desc.Dimension == D3D12_RESOURCE_DIMENSION_UNKNOWN) return;
    const DxgiFormatLayout layout(static_cast<uint32_t>(desc.Format));
    if (!layout.known()) return;
    const bool              volume = desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    const uint32_t          mips = desc.MipLevels == 0u ? 1u : desc.MipLevels;
    const uint32_t          layers = volume ? 1u : desc.DepthOrArraySize;
    const SubresourceLayout subresources(mips, layers, DxgiFormat(static_cast<uint32_t>(desc.Format)).planes());
    if (!subresources.holds(subresource)) return;
    const MipExtent extent(desc.Width, desc.Height, volume ? desc.DepthOrArraySize : 1u,
                           subresources.mip_of(subresource));
    if (extent.width() > UINT32_MAX) return;
    block_width_ = layout.element_width();
    block_height_ = layout.element_height();
    plane_ = subresource / (mips * layers);
    uint32_t width = static_cast<uint32_t>(extent.width());
    uint32_t height = extent.height();
    if (plane_ == 1u && static_cast<uint32_t>(desc.Format) >= first_video_format) {
        width = (width + 1u) / 2u;
        height = (height + 1u) / 2u;
    }
    whole_ = d3d12proto::Box{0u, 0u, 0u, width, height, extent.depth()};
    known_ = true;
}

bool D3d12SubresourceExtent::known() const
{
    AV_SCOPE("D3d12SubresourceExtent::known");
    return known_;
}

uint32_t D3d12SubresourceExtent::plane() const
{
    AV_SCOPE("D3d12SubresourceExtent::plane");
    return plane_;
}

const d3d12proto::Box &D3d12SubresourceExtent::whole() const
{
    AV_SCOPE("D3d12SubresourceExtent::whole");
    return whole_;
}

bool D3d12SubresourceExtent::holds(const d3d12proto::Box &region) const
{
    AV_SCOPE("D3d12SubresourceExtent::holds");
    return known_ && region.left <= region.right && region.top <= region.bottom && region.front <= region.back &&
           region.right <= rounded(whole_.right, block_width_) && region.bottom <= rounded(whole_.bottom, block_height_) &&
           region.back <= whole_.back;
}

}
