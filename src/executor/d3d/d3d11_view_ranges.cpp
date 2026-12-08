#include "executor/d3d/d3d11_view_ranges.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "proto/d3d/dxgi_format.hpp"

namespace av {

namespace {

constexpr uint8_t            no = ViewedExtent::absent;
constexpr uint32_t           on_buffer = D3D11_RESOURCE_DIMENSION_BUFFER;
constexpr uint32_t           on_1d = D3D11_RESOURCE_DIMENSION_TEXTURE1D;
constexpr uint32_t           on_2d = D3D11_RESOURCE_DIMENSION_TEXTURE2D;
constexpr uint32_t           on_3d = D3D11_RESOURCE_DIMENSION_TEXTURE3D;
constexpr uint32_t           raw_flag = 1u;
constexpr uint32_t           raw_bytes = 4u;
constexpr ViewedExtent::Span slices = ViewedExtent::Span::slices;

constexpr ViewedExtent::Members unknown = {0u, no, no, no, no, no, slices};
constexpr ViewedExtent::Members buffer = {on_buffer, no, no, no, no, no, slices};

// Indexed by view dimension; each says where the wire's args keep the view's mip and slice ranges.
constexpr ViewedExtent::Members srv_shapes[] = {unknown,
                                                buffer,
                                                {on_1d, 0u, 1u, no, no, no, slices},
                                                {on_1d, 0u, 1u, 2u, 3u, no, slices},
                                                {on_2d, 0u, 1u, no, no, no, slices},
                                                {on_2d, 0u, 1u, 2u, 3u, no, slices},
                                                {on_2d, no, no, no, no, no, slices},
                                                {on_2d, no, no, 0u, 1u, no, slices},
                                                {on_3d, 0u, 1u, no, no, no, slices},
                                                {on_2d, 0u, 1u, no, no, no, ViewedExtent::Span::cube},
                                                {on_2d, 0u, 1u, 2u, 3u, no, ViewedExtent::Span::cubes},
                                                buffer};
constexpr ViewedExtent::Members rtv_shapes[] = {unknown,
                                                buffer,
                                                {on_1d, 0u, no, no, no, no, slices},
                                                {on_1d, 0u, no, 1u, 2u, no, slices},
                                                {on_2d, 0u, no, no, no, no, slices},
                                                {on_2d, 0u, no, 1u, 2u, no, slices},
                                                {on_2d, no, no, no, no, no, slices},
                                                {on_2d, no, no, 0u, 1u, no, slices},
                                                {on_3d, 0u, no, 1u, 2u, no, ViewedExtent::Span::depth}};
constexpr ViewedExtent::Members dsv_shapes[] = {unknown,
                                                {on_1d, 0u, no, no, no, no, slices},
                                                {on_1d, 0u, no, 1u, 2u, no, slices},
                                                {on_2d, 0u, no, no, no, no, slices},
                                                {on_2d, 0u, no, 1u, 2u, no, slices},
                                                {on_2d, no, no, no, no, no, slices},
                                                {on_2d, no, no, 0u, 1u, no, slices}};
constexpr ViewedExtent::Members uav_shapes[] = {unknown,
                                                buffer,
                                                {on_1d, 0u, no, no, no, no, slices},
                                                {on_1d, 0u, no, 1u, 2u, no, slices},
                                                {on_2d, 0u, no, no, no, no, slices},
                                                {on_2d, 0u, no, 1u, 2u, no, slices},
                                                unknown,
                                                unknown,
                                                {on_3d, 0u, no, 1u, 2u, no, ViewedExtent::Span::depth}};

ViewedExtent extent_of(ID3D11Resource &resource, uint32_t &stride)
{
    AV_SCOPE("extent_of");
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource.GetType(&dimension);
    const uint32_t kind = static_cast<uint32_t>(dimension);
    if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER) {
        D3D11_BUFFER_DESC desc = {};
        static_cast<ID3D11Buffer &>(resource).GetDesc(&desc);
        stride = desc.StructureByteStride;
        return ViewedExtent(kind, desc.ByteWidth, 1u, 1u, 1u, 1u);
    }
    if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D) {
        D3D11_TEXTURE1D_DESC desc = {};
        static_cast<ID3D11Texture1D &>(resource).GetDesc(&desc);
        return ViewedExtent(kind, 0u, desc.MipLevels, desc.ArraySize, 1u, 1u);
    }
    if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        D3D11_TEXTURE2D_DESC desc = {};
        static_cast<ID3D11Texture2D &>(resource).GetDesc(&desc);
        return ViewedExtent(kind, 0u, desc.MipLevels, desc.ArraySize, 1u, 1u);
    }
    if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D) {
        D3D11_TEXTURE3D_DESC desc = {};
        static_cast<ID3D11Texture3D &>(resource).GetDesc(&desc);
        return ViewedExtent(kind, 0u, desc.MipLevels, 1u, desc.Depth, 1u);
    }
    return ViewedExtent(0u, 0u, 0u, 0u, 0u, 0u);
}

}

D3d11ViewRanges::D3d11ViewRanges(ID3D11Resource &resource) : stride_(0u), extent_(extent_of(resource, stride_))
{
    AV_SCOPE("D3d11ViewRanges::D3d11ViewRanges");
}

// DXVK takes the ranges as the Direct3D 11 runtime left them: it subtracts mips and slices unchecked and never
// bounds a buffer view's elements.
bool D3d11ViewRanges::admits(const ViewedExtent::Members *shapes, uint32_t count, const d3dproto::ViewDesc &desc,
                             bool raw) const
{
    AV_SCOPE("D3d11ViewRanges::admits");
    if (desc.dimension >= count || !extent_.holds(shapes[desc.dimension], desc.args)) return false;
    if (shapes[desc.dimension].dimension_ != on_buffer) return true;
    const uint32_t texel = DxgiFormat(desc.format).element_bytes();
    const uint32_t element = raw ? raw_bytes : (texel != 0u ? texel : stride_);
    return extent_.holds_elements(desc.args[0], desc.args[1], element);
}

bool D3d11ViewRanges::admits_shader_resource(const d3dproto::ViewDesc &desc) const
{
    AV_SCOPE("D3d11ViewRanges::admits_shader_resource");
    const bool raw = desc.dimension == D3D11_SRV_DIMENSION_BUFFEREX && (desc.flags & raw_flag) != 0u;
    return admits(srv_shapes, static_cast<uint32_t>(sizeof(srv_shapes) / sizeof(srv_shapes[0])), desc, raw);
}

bool D3d11ViewRanges::admits_render_target(const d3dproto::ViewDesc &desc) const
{
    AV_SCOPE("D3d11ViewRanges::admits_render_target");
    return admits(rtv_shapes, static_cast<uint32_t>(sizeof(rtv_shapes) / sizeof(rtv_shapes[0])), desc, false);
}

bool D3d11ViewRanges::admits_depth_stencil(const d3dproto::ViewDesc &desc) const
{
    AV_SCOPE("D3d11ViewRanges::admits_depth_stencil");
    return admits(dsv_shapes, static_cast<uint32_t>(sizeof(dsv_shapes) / sizeof(dsv_shapes[0])), desc, false);
}

bool D3d11ViewRanges::admits_unordered_access(const d3dproto::ViewDesc &desc) const
{
    AV_SCOPE("D3d11ViewRanges::admits_unordered_access");
    const bool raw = desc.dimension == D3D11_UAV_DIMENSION_BUFFER && (desc.flags & raw_flag) != 0u;
    return admits(uav_shapes, static_cast<uint32_t>(sizeof(uav_shapes) / sizeof(uav_shapes[0])), desc, raw);
}

}
