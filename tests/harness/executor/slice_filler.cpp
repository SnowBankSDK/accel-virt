#include "harness/executor/slice_filler.hpp"

#include "executor/shim/d3d11_host_device.hpp"
#include "harness/framework/test_registry.hpp"

namespace av {

SliceFiller::SliceFiller(D3d11HostDevice &device, std::uint32_t slice_bytes, std::uint32_t most_slices)
    : device_(device), most_slices_(most_slices), deferred_(nullptr), buffer_(nullptr), readback_(nullptr)
{
    const D3D11_BUFFER_DESC desc = {slice_bytes, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER,
                                    D3D11_CPU_ACCESS_WRITE, 0u, 0u};
    const D3D11_BUFFER_DESC read = {read_bytes, D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u, 0u};
    device_.lock(nullptr);
    CHECK(SUCCEEDED(device_.device()->CreateBuffer(&desc, nullptr, &buffer_)));
    CHECK(SUCCEEDED(device_.device()->CreateBuffer(&read, nullptr, &readback_)));
    CHECK(SUCCEEDED(device_.device()->CreateDeferredContext(0u, &deferred_)));
    device_.unlock();
}

SliceFiller::~SliceFiller()
{
    device_.lock(nullptr);
    if (deferred_ != nullptr) deferred_->Release();
    if (buffer_ != nullptr) buffer_->Release();
    if (readback_ != nullptr) readback_->Release();
    device_.unlock();
}

bool SliceFiller::fill()
{
    if (deferred_ == nullptr || buffer_ == nullptr) return false;
    HRESULT mapped = S_OK;
    device_.lock(nullptr);
    for (std::uint32_t slices = 0u; slices < most_slices_ && SUCCEEDED(mapped); slices++) {
        D3D11_MAPPED_SUBRESOURCE slice = {};
        mapped = deferred_->Map(buffer_, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &slice);
        if (SUCCEEDED(mapped)) deferred_->Unmap(buffer_, 0u);
    }
    device_.unlock();
    return mapped == E_OUTOFMEMORY;
}

// DXVK's queue thread frees what finished work held (the storage a discard renamed away) after the GPU ran it, so an
// event query can signal while that room is still to come, and room freed after the fill lets through the allocation
// a row expects refused. A read map returns only once the queue thread has retired the copy and every list before it.
void SliceFiller::settle()
{
    if (buffer_ == nullptr || readback_ == nullptr) return;
    const D3D11_BOX          head = {0u, 0u, 0u, read_bytes, 1u, 1u};
    D3D11_MAPPED_SUBRESOURCE read = {};
    device_.lock(nullptr);
    device_.context()->CopySubresourceRegion(readback_, 0u, 0u, 0u, 0u, buffer_, 0u, &head);
    CHECK_EQ(device_.context()->Map(readback_, 0u, D3D11_MAP_READ, 0u, &read), S_OK);
    device_.context()->Unmap(readback_, 0u);
    device_.unlock();
}

}
