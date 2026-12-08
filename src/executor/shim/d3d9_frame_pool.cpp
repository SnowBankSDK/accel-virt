#include "executor/shim/d3d9_frame_pool.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/d3d_headers.hpp"

namespace av {

D3d9FramePool::D3d9FramePool() : frames_()
{
    AV_SCOPE("D3d9FramePool::D3d9FramePool");
}

D3d9FramePool::~D3d9FramePool()
{
    AV_SCOPE("D3d9FramePool::~D3d9FramePool");
}

StagedFrame *D3d9FramePool::stage(IDirect3DDevice9 *device, IDirect3DSurface9 *source, uint32_t width,
                                  uint32_t height, uint32_t format, bool multisampled)
{
    AV_SCOPE("D3d9FramePool::stage");
    frames_.each([](Frame &frame) { frame.drop_forsaken(); });
    Frame *const chosen = frames_.claim(
        [&](const Frame &frame) { return frame.fits(device, width, height, format, multisampled); });
    if (chosen == nullptr) return nullptr;
    if (!chosen->take(device, source, width, height, format, multisampled)) {
        chosen->release();
        return nullptr;
    }
    return chosen;
}

// A frame holds a reference to the guest's device, so the device it copied from is let go when that device goes. The
// pool is the GPU's, shared by every session's thread, so a frame another session is staging or a reader holds is
// left to it.
void D3d9FramePool::forget_device(IDirect3DDevice9 *device)
{
    AV_SCOPE("D3d9FramePool::forget_device");
    frames_.sweep([device](Frame &frame) { frame.drop_from(device); },
                  [device](Frame &frame) { frame.forsake_from(device); });
}

void D3d9FramePool::clear()
{
    AV_SCOPE("D3d9FramePool::clear");
    frames_.sweep([](Frame &frame) { frame.drop(); }, [](Frame &) {});
}

D3d9FramePool::Frame::Frame()
    : device_(nullptr), surface_(nullptr), held_(nullptr), copied_(nullptr), multisampled_(false), staged_(false),
      format_(0u), mapped_(false), pixels_(nullptr), pitch_(0u)
{
    AV_SCOPE("D3d9FramePool::Frame::Frame");
}

D3d9FramePool::Frame::~Frame()
{
    AV_SCOPE("D3d9FramePool::Frame::~Frame");
    drop();
}

bool D3d9FramePool::Frame::fits(IDirect3DDevice9 *device, uint32_t width, uint32_t height, uint32_t format,
                                bool multisampled) const
{
    AV_SCOPE("D3d9FramePool::Frame::fits");
    return surface_ != nullptr && device_ == device && this->width() == width && this->height() == height && format_ == format &&
           multisampled_ == multisampled;
}

bool D3d9FramePool::Frame::make(IDirect3DDevice9 *device, uint32_t width, uint32_t height, uint32_t format,
                                bool multisampled)
{
    AV_SCOPE("D3d9FramePool::Frame::make");
    const D3DFORMAT as = static_cast<D3DFORMAT>(format);
    const bool made = SUCCEEDED(device->CreateOffscreenPlainSurface(width, height, as, D3DPOOL_SYSTEMMEM, &surface_,
                                                                    nullptr)) &&
                      SUCCEEDED(device->CreateQuery(D3DQUERYTYPE_EVENT, &copied_)) &&
                      SUCCEEDED(device->CreateRenderTarget(width, height, as, D3DMULTISAMPLE_NONE, 0u, FALSE, &held_,
                                                           nullptr));
    if (!made) {
        drop();
        return false;
    }
    device->AddRef();
    __atomic_store_n(&device_, device, __ATOMIC_RELEASE);
    multisampled_ = multisampled;
    size(width, height);
    format_ = format;
    return true;
}

bool D3d9FramePool::Frame::take(IDirect3DDevice9 *device, IDirect3DSurface9 *source, uint32_t width,
                                uint32_t height, uint32_t format, bool multisampled)
{
    AV_SCOPE("D3d9FramePool::Frame::take");
    if (!fits(device, width, height, format, multisampled)) {
        drop();
        if (!make(device, width, height, format, multisampled)) return false;
    }
    if (FAILED(device_->StretchRect(source, nullptr, held_, nullptr, D3DTEXF_NONE))) return false;
    staged_ = false;
    return true;
}

bool D3d9FramePool::Frame::copy_to_memory()
{
    AV_SCOPE("D3d9FramePool::Frame::copy_to_memory");
    if (FAILED(device_->GetRenderTargetData(held_, surface_))) return false;
    if (FAILED(copied_->Issue(D3DISSUE_END))) return false;
    staged_ = true;
    return true;
}

void D3d9FramePool::Frame::drop_from(IDirect3DDevice9 *device)
{
    AV_SCOPE("D3d9FramePool::Frame::drop_from");
    if (device_ == device) drop();
}

// Read while another thread holds the frame: at worst a frame just made over for another device is forsaken, and
// is then read as failed once and dropped when given back.
void D3d9FramePool::Frame::forsake_from(IDirect3DDevice9 *device)
{
    AV_SCOPE("D3d9FramePool::Frame::forsake_from");
    if (__atomic_load_n(&device_, __ATOMIC_ACQUIRE) == device) forsake();
}

// A frame still read when its device went is dropped once the reader gives it back.
void D3d9FramePool::Frame::drop_forsaken()
{
    AV_SCOPE("D3d9FramePool::Frame::drop_forsaken");
    if (!forsaken() || !claim()) return;
    drop();
    readmit();
    release();
}

void D3d9FramePool::Frame::drop()
{
    AV_SCOPE("D3d9FramePool::Frame::drop");
    if (surface_ != nullptr && mapped_) surface_->UnlockRect();
    if (surface_ != nullptr) surface_->Release();
    if (held_ != nullptr) held_->Release();
    if (copied_ != nullptr) copied_->Release();
    if (device_ != nullptr) device_->Release();
    surface_ = nullptr;
    held_ = nullptr;
    multisampled_ = false;
    staged_ = false;
    copied_ = nullptr;
    __atomic_store_n(&device_, nullptr, __ATOMIC_RELEASE);
    mapped_ = false;
    size(0u, 0u);
    format_ = 0u;
}

StagedFrame::Reading D3d9FramePool::Frame::map_when_copied(const uint8_t *&pixels, uint32_t &row_pitch)
{
    AV_SCOPE("D3d9FramePool::Frame::map_when_copied");
    if (!staged_ && !copy_to_memory()) return Reading::failed;
    if (!mapped_) {
        const HRESULT done = copied_->GetData(nullptr, 0u, D3DGETDATA_FLUSH);
        if (done == S_FALSE) return Reading::copying;
        D3DLOCKED_RECT locked = {};
        if (FAILED(done) || FAILED(surface_->LockRect(&locked, nullptr, D3DLOCK_READONLY))) return Reading::failed;
        mapped_ = true;
        pixels_ = static_cast<const uint8_t *>(locked.pBits);
        pitch_ = static_cast<uint32_t>(locked.Pitch);
    }
    pixels = pixels_;
    row_pitch = pitch_;
    return Reading::mapped;
}

void D3d9FramePool::Frame::unmap()
{
    AV_SCOPE("D3d9FramePool::Frame::unmap");
    if (!mapped_) return;
    surface_->UnlockRect();
    mapped_ = false;
}

}
