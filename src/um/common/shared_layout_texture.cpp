#include "um/common/shared_layout_texture.hpp"

#include "core/support/status.hpp"
#include "core/trace/function_scope.hpp"
#include "guest/kmt/kmt.hpp"
#include "proto/resources/shared_allocation_data.hpp"
#include "um/common/shared_layout_scope.hpp"

#include <dxgi1_2.h>
#include <windows.h>

namespace av {

SharedLayoutTexture::SharedLayoutTexture(Kmt &kmt)
    : kmt_(kmt), texture_(nullptr), handle_(0u), object_id_(0u), bytes_(0u)
{
    AV_SCOPE("SharedLayoutTexture::SharedLayoutTexture");
}

SharedLayoutTexture::~SharedLayoutTexture()
{
    AV_SCOPE("SharedLayoutTexture::~SharedLayoutTexture");
    drop();
}

void SharedLayoutTexture::drop()
{
    AV_SCOPE("SharedLayoutTexture::drop");
    if (handle_ != 0u) static_cast<void>(kmt_.close_shared_object(handle_));
    if (texture_ != nullptr) texture_->Release();
    texture_ = nullptr;
    handle_ = 0u;
    object_id_ = 0u;
    bytes_ = 0u;
}

bool SharedLayoutTexture::make(ID3D11Device &device, uint32_t kmt_device, const D3D11_TEXTURE2D_DESC &shape,
                               icd::SlotStorage storage)
{
    AV_SCOPE("SharedLayoutTexture::make");
    drop();
    D3D11_TEXTURE2D_DESC shared = shape;
    shared.MiscFlags |= D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    {
        const SharedLayoutScope asked(storage);
        if (FAILED(device.CreateTexture2D(&shared, nullptr, &texture_))) {
            texture_ = nullptr;
            return false;
        }
    }
    IDXGIResource1 *resource = nullptr;
    HANDLE          handle = nullptr;
    const bool      named =
        SUCCEEDED(texture_->QueryInterface(__uuidof(IDXGIResource1), reinterpret_cast<void **>(&resource))) &&
        SUCCEEDED(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                               nullptr, &handle));
    if (resource != nullptr) resource->Release();
    handle_ = named ? reinterpret_cast<uint64_t>(handle) : 0u;
    if (handle_ != 0u && identify(kmt_device)) return true;
    drop();
    return false;
}

bool SharedLayoutTexture::identify(uint32_t kmt_device)
{
    AV_SCOPE("SharedLayoutTexture::identify");
    SharedAllocationData carried;
    uint32_t             written = 0u;
    uint32_t             opened = 0u;
    const Status         read = kmt_.open_shared_object(kmt_device, handle_, opened, carried.lend(),
                                                        static_cast<uint32_t>(SharedAllocationData::encoded_size),
                                                        written);
    if (read != Status::ok) return false;
    static_cast<void>(kmt_.destroy_shared_allocation(kmt_device, opened));
    if (carried.reread(written) != Status::ok || !carried.assigned()) return false;
    object_id_ = carried.object_id();
    bytes_ = carried.size();
    return true;
}

ID3D11Texture2D *SharedLayoutTexture::take_texture()
{
    AV_SCOPE("SharedLayoutTexture::take_texture");
    ID3D11Texture2D *const taken = texture_;
    texture_ = nullptr;
    return taken;
}

uint64_t SharedLayoutTexture::take_handle()
{
    AV_SCOPE("SharedLayoutTexture::take_handle");
    const uint64_t taken = handle_;
    handle_ = 0u;
    return taken;
}

uint64_t SharedLayoutTexture::object_id() const
{
    AV_SCOPE("SharedLayoutTexture::object_id");
    return object_id_;
}

uint64_t SharedLayoutTexture::bytes() const
{
    AV_SCOPE("SharedLayoutTexture::bytes");
    return bytes_;
}

}
