#include "executor/d3d/d3d12_indirect_signature.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/d3d/d3d12_indirect_stride.hpp"
#include "executor/d3d/d3d12_root_layout.hpp"
#include "executor/shim/d3d_headers.hpp"

namespace av {

D3d12IndirectSignature::D3d12IndirectSignature(const d3d12proto::IndirectArgument *arguments, uint32_t count,
                                               uint32_t stride)
    : arguments_(arguments), count_(count), stride_(stride)
{
    AV_SCOPE("D3d12IndirectSignature::D3d12IndirectSignature");
}

bool D3d12IndirectSignature::addressed() const
{
    AV_SCOPE("D3d12IndirectSignature::addressed");
    for (uint32_t index = 0u; index < count_; index++) {
        const uint32_t type = arguments_[index].type;
        if (type == vertex_buffer_view || type == index_buffer_view || type == constant_buffer_view ||
            type == shader_resource_view || type == unordered_access_view)
            return true;
    }
    return false;
}

bool D3d12IndirectSignature::holds(const D3d12RootLayout *root, bool mesh_shaders) const
{
    AV_SCOPE("D3d12IndirectSignature::holds");
    if (count_ == 0u || count_ > max_arguments || stride_ == 0u || stride_ > max_stride || stride_ % word_bytes != 0u)
        return false;
    uint64_t bytes = 0u;
    for (uint32_t index = 0u; index < count_; index++) {
        const uint64_t taken = bytes_of(arguments_[index], root);
        if (taken == 0u) return false;
        const uint32_t type = arguments_[index].type;
        const bool     action = type == draw || type == draw_indexed || type == dispatch || type == dispatch_mesh;
        if ((action && index + 1u != count_) || (type == dispatch_mesh && !mesh_shaders)) return false;
        bytes += taken;
    }
    return bytes <= stride_;
}

uint64_t D3d12IndirectSignature::bytes_of(const d3d12proto::IndirectArgument &argument,
                                          const D3d12RootLayout *root) const
{
    AV_SCOPE("D3d12IndirectSignature::bytes_of");
    switch (argument.type) {
    case draw: return sizeof(D3D12_DRAW_ARGUMENTS);
    case draw_indexed: return sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
    case dispatch:
    case dispatch_mesh: return sizeof(D3D12_DISPATCH_ARGUMENTS);
    case vertex_buffer_view: return argument.a < max_vertex_slots ? sizeof(D3D12_VERTEX_BUFFER_VIEW) : 0u;
    case index_buffer_view: return sizeof(D3D12_INDEX_BUFFER_VIEW);
    case constant_buffer_view:
    case shader_resource_view:
    case unordered_access_view:
        return root != nullptr && root->has_descriptor(argument.a, argument.type - constant_buffer_view + root_cbv)
                   ? sizeof(D3D12_GPU_VIRTUAL_ADDRESS)
                   : 0u;
    case constant:
        return root != nullptr && root->has_constants(argument.a, argument.b, argument.c)
                   ? uint64_t{argument.c} * word_bytes
                   : 0u;
    default: return 0u;
    }
}

D3d12IndirectStride D3d12IndirectSignature::stride(const D3d12RootLayout *root) const
{
    AV_SCOPE("D3d12IndirectSignature::stride");
    bool     rebinds = false;
    uint32_t pipeline = 0u;
    for (uint32_t index = 0u; index < count_; index++) {
        const uint32_t type = arguments_[index].type;
        rebinds = rebinds || (type >= constant && type <= unordered_access_view);
        if (type == dispatch || type == dispatch_rays) pipeline = 1u;
    }
    return D3d12IndirectStride(stride_, addressed(), pipeline, rebinds && root != nullptr ? root->identity() : 0u);
}

ID3D12CommandSignature *D3d12IndirectSignature::make(ID3D12Device *device, ID3D12RootSignature *root,
                                                     const D3d12RootLayout *layout) const
{
    AV_SCOPE("D3d12IndirectSignature::make");
    D3D12_INDIRECT_ARGUMENT_DESC descs[max_arguments] = {};
    for (uint32_t index = 0u; index < count_; index++) {
        const d3d12proto::IndirectArgument &from = arguments_[index];
        D3D12_INDIRECT_ARGUMENT_DESC       &to = descs[index];
        to.Type = static_cast<D3D12_INDIRECT_ARGUMENT_TYPE>(from.type);
        to.Constant = {from.a, from.b, from.c};
    }
    const D3D12_COMMAND_SIGNATURE_DESC desc = {stride_, count_, descs, 0u};
    ID3D12CommandSignature *made = nullptr;
    if (FAILED(device->CreateCommandSignature(&desc, root, __uuidof(ID3D12CommandSignature),
                                              reinterpret_cast<void **>(&made))))
        return nullptr;
    if (stride(layout).stamp(made)) return made;
    made->Release();
    return nullptr;
}

}
