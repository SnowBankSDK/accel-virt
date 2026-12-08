#include "executor/d3d/staged_frame.hpp"
#include "executor/shim/d3d9_host_device.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr std::uint32_t edge = 64u;

av::D3d9HostDevice *host_device(av::LoaderHostApis &apis)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d9_device(index) != nullptr) return apis.d3d9_device(index);
    std::fprintf(stderr, "no GPU here runs DXVK's d3d9: nothing judged\n");
    return nullptr;
}

ULONG references(IDirect3DDevice9 *device)
{
    device->AddRef();
    return device->Release();
}

// A guest device with a render target to present.
class Presenting {
public:
    explicit Presenting(av::D3d9HostDevice &host) : host_(host)
    {
        CHECK_EQ(host.make_device(device_), 0);
        if (device_ != nullptr)
            CHECK(SUCCEEDED(device_->CreateRenderTarget(edge, edge, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0u, FALSE,
                                                        &target_, nullptr)));
    }
    ~Presenting()
    {
        if (device_ != nullptr) host_.forget_device(device_);
        if (target_ != nullptr) target_->Release();
        if (device_ != nullptr) device_->Release();
    }
    Presenting(const Presenting &) = delete;
    Presenting &operator=(const Presenting &) = delete;

    bool              made() const { return target_ != nullptr; }
    IDirect3DDevice9 *device() const { return device_; }
    av::StagedFrame  *stage() const
    {
        return host_.stage_frame(device_, target_, edge, edge, static_cast<std::uint32_t>(D3DFMT_A8R8G8B8), false);
    }

private:
    av::D3d9HostDevice &host_;
    IDirect3DDevice9   *device_ = nullptr;
    IDirect3DSurface9  *target_ = nullptr;
};

}

TEST(d3d9_frame_pool, a_device_the_guest_lets_go_is_held_by_no_idle_frame)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d9HostDevice *const host = host_device(apis);
    if (host == nullptr) return;
    Presenting guest(*host);
    if (!guest.made()) return;
    const ULONG before = references(guest.device());
    av::StagedFrame *const frame = guest.stage();
    CHECK(frame != nullptr);
    if (frame == nullptr) return;
    frame->release();
    CHECK(references(guest.device()) > before);
    host->forget_device(guest.device());
    CHECK_EQ(references(guest.device()), before);
}

TEST(d3d9_frame_pool, a_frame_still_read_when_its_device_goes_lets_it_go_once_given_back)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d9HostDevice *const host = host_device(apis);
    if (host == nullptr) return;
    Presenting guest(*host);
    Presenting other(*host);
    if (!guest.made() || !other.made()) return;
    const ULONG before = references(guest.device());
    av::StagedFrame *const read = guest.stage();
    CHECK(read != nullptr);
    if (read == nullptr) return;
    host->forget_device(guest.device());
    CHECK(references(guest.device()) > before);
    read->release();
    av::StagedFrame *const next = other.stage();
    CHECK(next != nullptr);
    if (next != nullptr) next->release();
    CHECK_EQ(references(guest.device()), before);
    const ULONG others = references(other.device());
    host->forget_device(guest.device());
    CHECK_EQ(references(other.device()), others);
}
