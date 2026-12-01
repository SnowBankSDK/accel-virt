#include "executor/d3d/d3d12_indirect_stride.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/d3d/d3d12_root_layout.hpp"
#include "executor/shim/d3d_headers.hpp"

namespace av {

namespace {
constexpr GUID stride_guid = {0xc0a6da73u, 0x99d7u, 0x49a0u, {0xb0u, 0x88u, 0xdfu, 0x4fu, 0x45u, 0x89u, 0x63u, 0x75u}};

}

D3d12IndirectStride::D3d12IndirectStride() : root_(0u), stride_(0u), pipeline_(0u), addressed_(false)
{
    AV_SCOPE("D3d12IndirectStride::D3d12IndirectStride");
}

D3d12IndirectStride::D3d12IndirectStride(uint32_t stride) : root_(0u), stride_(stride), pipeline_(0u), addressed_(false)
{
    AV_SCOPE("D3d12IndirectStride::D3d12IndirectStride");
}

D3d12IndirectStride::D3d12IndirectStride(uint32_t stride, bool addressed)
    : root_(0u), stride_(stride), pipeline_(0u), addressed_(addressed)
{
    AV_SCOPE("D3d12IndirectStride::D3d12IndirectStride");
}

D3d12IndirectStride::D3d12IndirectStride(uint32_t stride, bool addressed, uint32_t pipeline, uint64_t root)
    : root_(root), stride_(stride), pipeline_(pipeline), addressed_(addressed)
{
    AV_SCOPE("D3d12IndirectStride::D3d12IndirectStride");
}

bool D3d12IndirectStride::stamp(ID3D12CommandSignature *signature) const
{
    AV_SCOPE("D3d12IndirectStride::stamp");
    const Stamp stamp = {root_, stride_, addressed_ ? 1u : 0u, pipeline_, 0u};
    return SUCCEEDED(signature->SetPrivateData(stride_guid, sizeof stamp, &stamp));
}

bool D3d12IndirectStride::read(ID3D12CommandSignature *signature)
{
    AV_SCOPE("D3d12IndirectStride::read");
    Stamp stamp = {};
    UINT  size = sizeof stamp;
    if (FAILED(signature->GetPrivateData(stride_guid, &size, &stamp)) || size != sizeof stamp) return false;
    root_ = stamp.root_;
    stride_ = stamp.stride_;
    pipeline_ = stamp.pipeline_;
    addressed_ = stamp.addressed_ != 0u;
    return true;
}

bool D3d12IndirectStride::addressed() const
{
    AV_SCOPE("D3d12IndirectStride::addressed");
    return addressed_;
}

bool D3d12IndirectStride::reaches(uint64_t offset, uint32_t count, uint64_t width) const
{
    AV_SCOPE("D3d12IndirectStride::reaches");
    return offset % word_bytes == 0u && offset <= width && uint64_t{count} * stride_ <= width - offset;
}

uint32_t D3d12IndirectStride::pipeline() const
{
    AV_SCOPE("D3d12IndirectStride::pipeline");
    return pipeline_;
}

bool D3d12IndirectStride::runs_under(const D3d12RootLayout *bound) const
{
    AV_SCOPE("D3d12IndirectStride::runs_under");
    return root_ == 0u || (bound != nullptr && bound->identity() == root_);
}

}
