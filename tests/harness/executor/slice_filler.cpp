#include "harness/executor/slice_filler.hpp"

#include "executor/shim/d3d11_host_device.hpp"
#include "harness/framework/test_registry.hpp"

#include <time.h>

namespace av {

SliceFiller::SliceFiller(D3d11HostDevice &device, std::uint32_t slice_bytes, std::uint32_t most_slices)
    : device_(device), most_slices_(most_slices), deferred_(nullptr), buffer_(nullptr)
{
    const D3D11_BUFFER_DESC desc = {slice_bytes, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER,
                                    D3D11_CPU_ACCESS_WRITE, 0u, 0u};
    device_.lock(nullptr);
    CHECK(SUCCEEDED(device_.device()->CreateBuffer(&desc, nullptr, &buffer_)));
    CHECK(SUCCEEDED(device_.device()->CreateDeferredContext(0u, &deferred_)));
    device_.unlock();
}

SliceFiller::~SliceFiller()
{
    device_.lock(nullptr);
    if (deferred_ != nullptr) deferred_->Release();
    if (buffer_ != nullptr) buffer_->Release();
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

void SliceFiller::settle()
{
    constexpr std::uint32_t most_polls = 5000u;
    const timespec          pause = {0, 1000000};
    const D3D11_QUERY_DESC  desc = {D3D11_QUERY_EVENT, 0u};
    ID3D11Query            *idle = nullptr;
    device_.lock(nullptr);
    CHECK(SUCCEEDED(device_.device()->CreateQuery(&desc, &idle)));
    if (idle == nullptr) {
        device_.unlock();
        return;
    }
    device_.context()->End(idle);
    BOOL done = FALSE;
    for (std::uint32_t polls = 0u;
         polls < most_polls && device_.context()->GetData(idle, &done, sizeof(done), 0u) == S_FALSE; polls++)
        nanosleep(&pause, nullptr);
    CHECK(done == TRUE);
    idle->Release();
    device_.unlock();
}

}
