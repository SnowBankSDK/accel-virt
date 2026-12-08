#include "executor/d3d/d3d12_view_writer.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/d3d/d3d12_address_map.hpp"
#include "executor/d3d/d3d_object_table.hpp"
#include "executor/d3d/viewed_extent.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "proto/d3d/dxgi_format.hpp"
#include "proto/d3d/dxgi_format_layout.hpp"

namespace av {

namespace {

constexpr uint32_t wire_args = 6u;
constexpr uint32_t buffer_dimension = 1u;
constexpr uint32_t constant_alignment = 256u;
constexpr uint32_t most_constant_bytes = 65536u;

constexpr uint32_t raw_buffer_bytes = 4u;
constexpr uint32_t raw_flag = 1u;
constexpr uint32_t counter_bytes = 4u;
constexpr uint8_t  no = ViewedExtent::absent;
constexpr uint32_t on_buffer = D3D12_RESOURCE_DIMENSION_BUFFER;
constexpr uint32_t on_1d = D3D12_RESOURCE_DIMENSION_TEXTURE1D;
constexpr uint32_t on_2d = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
constexpr uint32_t on_3d = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
constexpr ViewedExtent::Span slices = ViewedExtent::Span::slices;
constexpr ViewedExtent::Span cube = ViewedExtent::Span::cube;
constexpr ViewedExtent::Span cubes = ViewedExtent::Span::cubes;
constexpr ViewedExtent::Span depth = ViewedExtent::Span::depth;

// members: the resource dimension a view dimension takes and where its mip, slice and plane ranges sit in args.
struct Shape {
    uint32_t              words;
    bool                  lod;
    bool                  known;
    ViewedExtent::Members members;
};
constexpr Shape unknown_shape = {0u, false, false, {0u, no, no, no, no, no, slices}};
constexpr Shape srv_shapes[] = {unknown_shape,
                                {0u, false, true, {on_buffer, no, no, no, no, no, slices}},
                                {2u, true, true, {on_1d, 0u, 1u, no, no, no, slices}},
                                {4u, true, true, {on_1d, 0u, 1u, 2u, 3u, no, slices}},
                                {3u, true, true, {on_2d, 0u, 1u, no, no, 2u, slices}},
                                {5u, true, true, {on_2d, 0u, 1u, 2u, 3u, 4u, slices}},
                                {0u, false, true, {on_2d, no, no, no, no, no, slices}},
                                {2u, false, true, {on_2d, no, no, 0u, 1u, no, slices}},
                                {2u, true, true, {on_3d, 0u, 1u, no, no, no, slices}},
                                {2u, true, true, {on_2d, 0u, 1u, no, no, no, cube}},
                                {4u, true, true, {on_2d, 0u, 1u, 2u, 3u, no, cubes}}};
constexpr Shape uav_shapes[] = {unknown_shape,
                                {0u, false, true, {on_buffer, no, no, no, no, no, slices}},
                                {1u, false, true, {on_1d, 0u, no, no, no, no, slices}},
                                {3u, false, true, {on_1d, 0u, no, 1u, 2u, no, slices}},
                                {2u, false, true, {on_2d, 0u, no, no, no, 1u, slices}},
                                {4u, false, true, {on_2d, 0u, no, 1u, 2u, 3u, slices}},
                                unknown_shape,
                                unknown_shape,
                                {3u, false, true, {on_3d, 0u, no, 1u, 2u, no, depth}}};
constexpr Shape rtv_shapes[] = {unknown_shape,
                                {0u, false, true, {on_buffer, no, no, no, no, no, slices}},
                                {1u, false, true, {on_1d, 0u, no, no, no, no, slices}},
                                {3u, false, true, {on_1d, 0u, no, 1u, 2u, no, slices}},
                                {2u, false, true, {on_2d, 0u, no, no, no, 1u, slices}},
                                {4u, false, true, {on_2d, 0u, no, 1u, 2u, 3u, slices}},
                                {0u, false, true, {on_2d, no, no, no, no, no, slices}},
                                {2u, false, true, {on_2d, no, no, 0u, 1u, no, slices}},
                                {3u, false, true, {on_3d, 0u, no, 1u, 2u, no, depth}}};
constexpr Shape dsv_shapes[] = {unknown_shape,
                                {1u, false, true, {on_1d, 0u, no, no, no, no, slices}},
                                {3u, false, true, {on_1d, 0u, no, 1u, 2u, no, slices}},
                                {1u, false, true, {on_2d, 0u, no, no, no, no, slices}},
                                {3u, false, true, {on_2d, 0u, no, 1u, 2u, no, slices}},
                                {0u, false, true, {on_2d, no, no, no, no, no, slices}},
                                {2u, false, true, {on_2d, no, no, 0u, 1u, no, slices}}};

ViewedExtent extent_of(ID3D12Resource &viewed)
{
    AV_SCOPE("extent_of");
    const D3D12_RESOURCE_DESC desc = viewed.GetDesc();
    const bool                volume = desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    return ViewedExtent(static_cast<uint32_t>(desc.Dimension), desc.Width, desc.MipLevels,
                        volume ? 1u : desc.DepthOrArraySize, volume ? desc.DepthOrArraySize : 1u,
                        DxgiFormat(static_cast<uint32_t>(desc.Format)).planes());
}

// A buffer view's elements are its structure, a raw view's words, or else its format's texels.
uint64_t element_bytes(const d3d12proto::ViewDesc &desc, uint32_t stride, bool raw)
{
    AV_SCOPE("element_bytes");
    if (stride != 0u) return stride;
    return raw ? raw_buffer_bytes : DxgiFormat(desc.format).element_bytes();
}

// vkd3d-proton takes the ranges as the Direct3D 12 runtime left them, and subtracts them unchecked.
bool fits(ID3D12Resource &viewed, const Shape &shape, const d3d12proto::ViewDesc &desc, uint32_t stride, bool raw)
{
    AV_SCOPE("fits");
    const ViewedExtent extent = extent_of(viewed);
    if (!extent.holds(shape.members, desc.args)) return false;
    return shape.members.dimension_ != on_buffer ||
           extent.holds_elements(desc.first_element, desc.args[0], element_bytes(desc, stride, raw));
}

bool counts_into(ID3D12Resource &counter, uint64_t offset)
{
    AV_SCOPE("counts_into");
    const D3D12_RESOURCE_DESC desc = counter.GetDesc();
    return desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && offset % counter_bytes == 0u &&
           ViewedExtent(on_buffer, desc.Width, 1u, 1u, 1u, 1u).holds_elements(offset / counter_bytes, 1u, counter_bytes);
}

template <size_t N> const Shape *shape_of(const Shape (&shapes)[N], uint32_t dimension)
{
    AV_SCOPE("shape_of");
    return dimension < N && shapes[dimension].known ? &shapes[dimension] : nullptr;
}

}

D3d12ViewWriter::D3d12ViewWriter(const D3dObjectTable &objects, const D3d12AddressMap &addresses)
    : objects_(objects), addresses_(addresses), device_(nullptr)
{
    AV_SCOPE("D3d12ViewWriter::D3d12ViewWriter");
}

void D3d12ViewWriter::bind(ID3D12Device *device)
{
    AV_SCOPE("D3d12ViewWriter::bind");
    device_ = device;
}

ID3D12Resource *D3d12ViewWriter::resource(uint32_t id) const
{
    AV_SCOPE("D3d12ViewWriter::resource");
    return static_cast<ID3D12Resource *>(static_cast<void *>(objects_.find(id, D3dObjectKind::resource12)));
}

bool D3d12ViewWriter::members(void *union_members, uint32_t count, bool lod, const d3d12proto::ViewDesc &desc) const
{
    AV_SCOPE("D3d12ViewWriter::members");
    if (count > wire_args) return false;
    uint32_t *const words = static_cast<uint32_t *>(union_members);
    for (uint32_t index = 0u; index < count; index++) words[index] = desc.args[index];
    if (lod) __builtin_memcpy(words + count, &desc.min_lod, sizeof(float));
    return true;
}

bool D3d12ViewWriter::shader_resource(size_t at, bool has_desc, const d3d12proto::ViewDesc &desc) const
{
    AV_SCOPE("D3d12ViewWriter::shader_resource");
    if (device_ == nullptr) return false;
    ID3D12Resource *const viewed = resource(desc.resource);
    if (desc.resource != 0u && viewed == nullptr) return false;
    const D3D12_CPU_DESCRIPTOR_HANDLE handle = {at};
    if (!has_desc) {
        if (viewed == nullptr) return false;
        device_->CreateShaderResourceView(viewed, nullptr, handle);
        return true;
    }
    const Shape *const shape = shape_of(srv_shapes, desc.dimension);
    if (shape == nullptr || !DxgiFormatLayout(desc.format).known()) return false;
    D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
    view.Format = static_cast<DXGI_FORMAT>(desc.format);
    view.ViewDimension = static_cast<D3D12_SRV_DIMENSION>(desc.dimension);
    view.Shader4ComponentMapping = desc.mapping;
    if (desc.dimension == buffer_dimension) {
        view.Buffer.FirstElement = desc.first_element;
        view.Buffer.NumElements = desc.args[0];
        view.Buffer.StructureByteStride = desc.args[1];
        view.Buffer.Flags = static_cast<D3D12_BUFFER_SRV_FLAGS>(desc.flags);
    } else if (!members(&view.Texture2D, shape->words, shape->lod, desc)) {
        return false;
    }
    if (viewed != nullptr && !fits(*viewed, *shape, desc, desc.args[1], (desc.flags & raw_flag) != 0u)) return false;
    device_->CreateShaderResourceView(viewed, &view, handle);
    return true;
}

bool D3d12ViewWriter::unordered_access(size_t at, bool has_desc, const d3d12proto::ViewDesc &desc) const
{
    AV_SCOPE("D3d12ViewWriter::unordered_access");
    if (device_ == nullptr) return false;
    ID3D12Resource *const viewed = resource(desc.resource);
    ID3D12Resource *const counter = resource(desc.counter_resource);
    if ((desc.resource != 0u && viewed == nullptr) || (desc.counter_resource != 0u && counter == nullptr))
        return false;
    const D3D12_CPU_DESCRIPTOR_HANDLE handle = {at};
    if (!has_desc) {
        if (viewed == nullptr) return false;
        device_->CreateUnorderedAccessView(viewed, counter, nullptr, handle);
        return true;
    }
    const Shape *const shape = shape_of(uav_shapes, desc.dimension);
    if (shape == nullptr || !DxgiFormatLayout(desc.format).known()) return false;
    D3D12_UNORDERED_ACCESS_VIEW_DESC view = {};
    view.Format = static_cast<DXGI_FORMAT>(desc.format);
    view.ViewDimension = static_cast<D3D12_UAV_DIMENSION>(desc.dimension);
    if (desc.dimension == buffer_dimension) {
        view.Buffer.FirstElement = desc.first_element;
        view.Buffer.NumElements = desc.args[0];
        view.Buffer.StructureByteStride = desc.args[1];
        view.Buffer.CounterOffsetInBytes = desc.counter_offset;
        view.Buffer.Flags = static_cast<D3D12_BUFFER_UAV_FLAGS>(desc.flags);
    } else if (!members(&view.Texture2D, shape->words, shape->lod, desc)) {
        return false;
    }
    if (viewed != nullptr && !fits(*viewed, *shape, desc, desc.args[1], (desc.flags & raw_flag) != 0u)) return false;
    if (counter != nullptr && !counts_into(*counter, desc.counter_offset)) return false;
    device_->CreateUnorderedAccessView(viewed, counter, &view, handle);
    return true;
}

bool D3d12ViewWriter::render_target(size_t at, bool has_desc, const d3d12proto::ViewDesc &desc) const
{
    AV_SCOPE("D3d12ViewWriter::render_target");
    if (device_ == nullptr) return false;
    ID3D12Resource *const viewed = resource(desc.resource);
    if (desc.resource != 0u && viewed == nullptr) return false;
    const D3D12_CPU_DESCRIPTOR_HANDLE handle = {at};
    if (!has_desc) {
        if (viewed == nullptr) return false;
        device_->CreateRenderTargetView(viewed, nullptr, handle);
        return true;
    }
    const Shape *const shape = shape_of(rtv_shapes, desc.dimension);
    if (shape == nullptr || !DxgiFormatLayout(desc.format).known()) return false;
    D3D12_RENDER_TARGET_VIEW_DESC view = {};
    view.Format = static_cast<DXGI_FORMAT>(desc.format);
    view.ViewDimension = static_cast<D3D12_RTV_DIMENSION>(desc.dimension);
    if (desc.dimension == buffer_dimension) {
        view.Buffer.FirstElement = desc.first_element;
        view.Buffer.NumElements = desc.args[0];
    } else if (!members(&view.Texture2D, shape->words, shape->lod, desc)) {
        return false;
    }
    if (viewed != nullptr && !fits(*viewed, *shape, desc, 0u, false)) return false;
    device_->CreateRenderTargetView(viewed, &view, handle);
    return true;
}

bool D3d12ViewWriter::depth_stencil(size_t at, bool has_desc, const d3d12proto::ViewDesc &desc) const
{
    AV_SCOPE("D3d12ViewWriter::depth_stencil");
    if (device_ == nullptr) return false;
    ID3D12Resource *const viewed = resource(desc.resource);
    if (desc.resource != 0u && viewed == nullptr) return false;
    const D3D12_CPU_DESCRIPTOR_HANDLE handle = {at};
    if (!has_desc) {
        if (viewed == nullptr) return false;
        device_->CreateDepthStencilView(viewed, nullptr, handle);
        return true;
    }
    const Shape *const shape = shape_of(dsv_shapes, desc.dimension);
    if (shape == nullptr || !DxgiFormatLayout(desc.format).known()) return false;
    D3D12_DEPTH_STENCIL_VIEW_DESC view = {};
    view.Format = static_cast<DXGI_FORMAT>(desc.format);
    view.ViewDimension = static_cast<D3D12_DSV_DIMENSION>(desc.dimension);
    view.Flags = static_cast<D3D12_DSV_FLAGS>(desc.flags);
    if (!members(&view.Texture2D, shape->words, shape->lod, desc)) return false;
    if (viewed != nullptr && !fits(*viewed, *shape, desc, 0u, false)) return false;
    device_->CreateDepthStencilView(viewed, &view, handle);
    return true;
}

bool D3d12ViewWriter::constant_buffer(size_t at, uint64_t address, uint32_t size) const
{
    AV_SCOPE("D3d12ViewWriter::constant_buffer");
    if (device_ == nullptr || size > most_constant_bytes || size % constant_alignment != 0u) return false;
    D3D12_CONSTANT_BUFFER_VIEW_DESC view = {};
    if (address != 0u) {
        view.BufferLocation = addresses_.translate(address, size);
        if (view.BufferLocation == 0u) return false;
    }
    view.SizeInBytes = size;
    device_->CreateConstantBufferView(&view, D3D12_CPU_DESCRIPTOR_HANDLE{at});
    return true;
}

bool D3d12ViewWriter::sampler(size_t at, const d3d12proto::SamplerDesc &desc) const
{
    AV_SCOPE("D3d12ViewWriter::sampler");
    if (device_ == nullptr) return false;
    D3D12_SAMPLER_DESC made = {};
    made.Filter = static_cast<D3D12_FILTER>(desc.filter);
    made.AddressU = static_cast<D3D12_TEXTURE_ADDRESS_MODE>(desc.address_u);
    made.AddressV = static_cast<D3D12_TEXTURE_ADDRESS_MODE>(desc.address_v);
    made.AddressW = static_cast<D3D12_TEXTURE_ADDRESS_MODE>(desc.address_w);
    made.MipLODBias = desc.mip_lod_bias;
    made.MaxAnisotropy = desc.max_anisotropy;
    made.ComparisonFunc = static_cast<D3D12_COMPARISON_FUNC>(desc.comparison);
    for (uint32_t channel = 0u; channel < 4u; channel++) made.BorderColor[channel] = desc.border_color[channel];
    made.MinLOD = desc.min_lod;
    made.MaxLOD = desc.max_lod;
    device_->CreateSampler(&made, D3D12_CPU_DESCRIPTOR_HANDLE{at});
    return true;
}

}
