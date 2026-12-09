#include "executor/shim/d3d12_presentation.hpp"

#include "executor/sharing/session_shares.hpp"

#include "core/log/driver_log.hpp"
#include "core/support/scope_exit.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d12_host_device.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/shim/dxvk_vulkan_device.hpp"
#include "executor/shim/surface_identity.hpp"

#include <unistd.h>

namespace av {

D3d12Presentation::D3d12Presentation(DriverLog &lines)
    : lines_(lines), device12_(nullptr), device11_(nullptr), shares_(nullptr), fence_(nullptr), order_()
{
    AV_SCOPE("D3d12Presentation::D3d12Presentation");
}

D3d12Presentation::~D3d12Presentation()
{
    AV_SCOPE("D3d12Presentation::~D3d12Presentation");
    release();
}

void D3d12Presentation::bind(D3d12HostDevice *device12, D3d11HostDevice *device11, SessionShares *shares)
{
    AV_SCOPE("D3d12Presentation::bind");
    release();
    device12_ = device12;
    device11_ = device11;
    shares_ = shares;
}

bool D3d12Presentation::share(ID3D12Resource *resource, uint64_t key)
{
    AV_SCOPE("D3d12Presentation::share");
    if (device12_ == nullptr || device11_ == nullptr || shares_ == nullptr || resource == nullptr || key == 0u)
        return false;
    const D3D12_RESOURCE_DESC desc = resource->GetDesc();
    D3D12_HEAP_PROPERTIES     heap = {};
    D3D12_HEAP_FLAGS          heap_flags = D3D12_HEAP_FLAG_NONE;
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || FAILED(resource->GetHeapProperties(&heap, &heap_flags)) ||
        (heap_flags & D3D12_HEAP_FLAG_SHARED) == 0)
        return false;
    if (shares_->publish_resource(key, resource, ShareOrigin::d3d12) != Status::ok) return false;
    return SurfaceIdentity(key).mark(resource);
}

bool D3d12Presentation::present(ID3D12CommandQueue *queue)
{
    AV_SCOPE("D3d12Presentation::present");
    if (queue == nullptr || !connect()) return false;
    if (FAILED(queue->Signal(fence_, order_.next()))) return false;
    device11_->lock(nullptr);
    ScopeExit unlock([this] { device11_->unlock(); });
    return order_.presented();
}

void D3d12Presentation::release()
{
    AV_SCOPE("D3d12Presentation::release");
    order_.release();
    if (fence_ != nullptr) fence_->Release();
    fence_ = nullptr;
}

bool D3d12Presentation::connect()
{
    AV_SCOPE("D3d12Presentation::connect");
    if (order_.connected()) return true;
    if (device12_ == nullptr || device11_ == nullptr || !device11_->vulkan().connected()) return false;
    ID3D12Fence *made = nullptr;
    if (FAILED(device12_->device()->CreateFence(0u, D3D12_FENCE_FLAG_SHARED, __uuidof(ID3D12Fence),
                                                reinterpret_cast<void **>(&made))))
        return false;
    SharedPayload timeline;
    if (!device12_->export_fence(made, timeline) || !order_.connect(*device11_, timeline)) {
        made->Release();
        lines_.write("no timeline shared with DXVK; presents cannot be shown");
        return false;
    }
    fence_ = made;
    return true;
}

}
