#include "core/support/object_storage.hpp"
#include "fixtures/d3d/triangle_ps.hpp"
#include "fixtures/d3d/triangle_vs.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/host_ram_ledger.hpp"
#include "executor/sharing/host_shares.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/carried_share.hpp"
#include "executor/shim/context_gate.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d9_host_device.hpp"
#include "executor/shim/d3d9_vulkan_lane.hpp"
#include "executor/shim/dxvk_vulkan_device.hpp"
#include "executor/shim/exportable_images.hpp"
#include "executor/shim/surface_identity.hpp"
#include "executor/vram_ledger.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/executor/memory_squeeze.hpp"
#include "harness/executor/slice_filler.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"
#include "proto/generated/d3d9/d3d9_dispatch_client.h"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <pthread.h>
#include <sched.h>
#include <thread>
#include <time.h>
#include <unistd.h>

namespace av {

struct D3dBackendProbe {
    static HRESULT map_when_copied(D3dBackend &backend, ID3D11Resource *staging, D3D11_MAPPED_SUBRESOURCE &mapped)
    {
        return backend.map_when_copied(staging, 0u, mapped);
    }
    static D3d9Session &d3d9(D3dBackend &backend) { return backend.d3d9_; }
};

struct D3d9SessionProbe {
    static IDirect3DDevice9 *device(const D3d9Session &session) { return session.device(); }
};

}

namespace {

using namespace av::d3dproto;

constexpr std::uint32_t format_b8g8r8a8 = 87u;
constexpr std::uint32_t bind_render_target = 0x20u;
constexpr std::uint32_t rtv_texture2d = 4u;
constexpr std::uint32_t size = 16u;
constexpr std::uint32_t dxgi_error_device_removed = 0x887A0005u;
constexpr std::uint32_t dxgi_error_device_reset = 0x887A0007u;
constexpr std::uint32_t dxgi_error_was_still_drawing = 0x887A000Au;
constexpr std::uint32_t dxgi_error_driver_internal_error = 0x887A0020u;

av::D3d11HostDevice *host_device(av::LoaderHostApis &apis)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d11_device(index) != nullptr) return apis.d3d11_device(index);
    std::fprintf(stderr, "no GPU here runs DXVK: nothing judged\n");
    return nullptr;
}

std::uint64_t now_ms()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<std::uint64_t>(now.tv_sec) * 1000u + static_cast<std::uint64_t>(now.tv_nsec) / 1000000u;
}

struct Pad {
    std::atomic<std::uint32_t> raised{0u};
};

void raise_pad(void *context) { static_cast<Pad *>(context)->raised++; }

std::uint32_t settled(Pad &pad)
{
    std::uint32_t seen = pad.raised.load();
    for (std::uint32_t quiet = 0u; quiet < 20u;) {
        const timespec pause = {0, 1000000};
        nanosleep(&pause, nullptr);
        const std::uint32_t now = pad.raised.load();
        quiet = now == seen ? quiet + 1u : 0u;
        seen = now;
    }
    return seen;
}

void make_cleared_target(av::D3dLoopback &wire, std::uint32_t device, const Float4 &colour)
{
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, device, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    ResourceDesc target = {};
    target.dimension = 3u;
    target.width = size;
    target.height = size;
    target.depth_or_array = 1u;
    target.mip_levels = 1u;
    target.format = format_b8g8r8a8;
    target.sample_count = 1u;
    target.bind_flags = bind_render_target;
    CHECK(av_d3d_CreateResource(wire, 1u, target, 0u, 0u, 0u));
    ViewDesc rtv = {};
    rtv.resource = 1u;
    rtv.format = format_b8g8r8a8;
    rtv.dimension = rtv_texture2d;
    CHECK(av_d3d_CreateRenderTargetView(wire, 2u, rtv));
    CHECK(av_d3d_ClearRenderTargetView(wire, 2u, colour));
}

std::uint32_t read_target(av::D3dLoopback &wire, std::uint32_t &texel, std::uint32_t resource = 1u)
{
    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t       hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t       read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, resource, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    texel = static_cast<std::uint32_t>(pixels[0]) | static_cast<std::uint32_t>(pixels[1]) << 8u |
            static_cast<std::uint32_t>(pixels[2]) << 16u | static_cast<std::uint32_t>(pixels[3]) << 24u;
    return hresult;
}

av::ObjectStorage<av::D3dBackend> first_backend, second_backend, third_backend;
av::SessionShares                 first_shares, second_shares, third_shares;

class HeldBackend {
public:
    HeldBackend(av::ObjectStorage<av::D3dBackend> &storage, av::ExecutorLog &log) : storage_(storage)
    {
        CHECK_STATUS(storage_.construct(log), av::Status::ok);
    }
    ~HeldBackend() { storage_.destroy(); }
    HeldBackend(const HeldBackend &) = delete;
    HeldBackend &operator=(const HeldBackend &) = delete;

    av::D3dBackend &backend() { return storage_.object(); }

private:
    av::ObjectStorage<av::D3dBackend> &storage_;
};

struct Watchdog {
    std::atomic<bool> done{false};
    std::uint32_t     seconds = 0u;
};

void *watch(void *argument)
{
    Watchdog *const dog = static_cast<Watchdog *>(argument);
    for (std::uint32_t tenths = 0u; tenths < dog->seconds * 10u; tenths++) {
        if (dog->done.load()) return nullptr;
        const timespec pause = {0, 100000000};
        nanosleep(&pause, nullptr);
    }
    std::fprintf(stderr, "FAIL: a wait on the lost device did not return in %u s\n", dog->seconds);
    _exit(1);
}

using SubmitGate = void (*)(VkDevice);
using SubmitCount = std::uint64_t (*)(VkDevice);

class SubmitHold {
public:
    explicit SubmitHold(av::D3d11HostDevice &device)
        : device_(device.vulkan().table().device()),
          hold_(reinterpret_cast<SubmitGate>(vkGetDeviceProcAddr(device_, "vkAvHoldSubmitsAV"))),
          release_(reinterpret_cast<SubmitGate>(vkGetDeviceProcAddr(device_, "vkAvReleaseSubmitsAV"))),
          count_(reinterpret_cast<SubmitCount>(vkGetDeviceProcAddr(device_, "vkAvSubmitCountAV")))
    {
    }

    bool          loaded() const { return hold_ != nullptr && release_ != nullptr && count_ != nullptr; }
    void          hold() const { hold_(device_); }
    void          release() const { release_(device_); }
    std::uint64_t submitted() const { return count_(device_); }

private:
    VkDevice    device_;
    SubmitGate  hold_;
    SubmitGate  release_;
    SubmitCount count_;
};

class DeviceStall {
public:
    explicit DeviceStall(VkDevice device)
        : device_(device),
          stall_(reinterpret_cast<SubmitGate>(vkGetDeviceProcAddr(device_, "vkAvStallDeviceAV"))),
          resume_(reinterpret_cast<SubmitGate>(vkGetDeviceProcAddr(device_, "vkAvResumeDeviceAV"))),
          resets_(reinterpret_cast<SubmitCount>(vkGetDeviceProcAddr(device_, "vkAvPendingResetsAV")))
    {
    }

    bool          loaded() const { return stall_ != nullptr && resume_ != nullptr && resets_ != nullptr; }
    void          stall() const { stall_(device_); }
    void          resume() const { resume_(device_); }
    std::uint64_t pending_resets() const { return resets_(device_); }

private:
    VkDevice    device_;
    SubmitGate  stall_;
    SubmitGate  resume_;
    SubmitCount resets_;
};

class LateRelease {
public:
    LateRelease(const SubmitHold &hold, std::uint32_t seconds) : hold_(hold), seconds_(seconds), done_(false)
    {
        pthread_condattr_t attributes;
        pthread_condattr_init(&attributes);
        pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
        pthread_cond_init(&finished_, &attributes);
        pthread_condattr_destroy(&attributes);
        pthread_mutex_init(&mutex_, nullptr);
        CHECK_EQ(pthread_create(&watcher_, nullptr, &LateRelease::watch, this), 0);
    }
    ~LateRelease()
    {
        pthread_mutex_lock(&mutex_);
        done_ = true;
        pthread_cond_broadcast(&finished_);
        pthread_mutex_unlock(&mutex_);
        pthread_join(watcher_, nullptr);
        pthread_cond_destroy(&finished_);
        pthread_mutex_destroy(&mutex_);
    }
    LateRelease(const LateRelease &) = delete;
    LateRelease &operator=(const LateRelease &) = delete;

private:
    static void *watch(void *argument)
    {
        LateRelease *const late = static_cast<LateRelease *>(argument);
        timespec           deadline = {};
        clock_gettime(CLOCK_MONOTONIC, &deadline);
        deadline.tv_sec += static_cast<time_t>(late->seconds_);
        pthread_mutex_lock(&late->mutex_);
        int waited = 0;
        while (!late->done_ && waited != ETIMEDOUT) waited = pthread_cond_timedwait(&late->finished_, &late->mutex_, &deadline);
        const bool done = late->done_;
        pthread_mutex_unlock(&late->mutex_);
        if (done) return nullptr;
        std::fprintf(stderr, "the held submissions are released after %u s: the readback did not return\n", late->seconds_);
        late->hold_.release();
        return nullptr;
    }

    const SubmitHold &hold_;
    std::uint32_t     seconds_;
    bool              done_;
    pthread_mutex_t   mutex_;
    pthread_cond_t    finished_;
    pthread_t         watcher_;
};

enum class AfterLock { release_submits, lose_device, nothing };

struct OtherSession {
    av::D3d11HostDevice    *device = nullptr;
    ID3DDeviceContextState *state = nullptr;
    const SubmitHold       *hold = nullptr;
    AfterLock               after = AfterLock::nothing;
    std::atomic<bool>       readback_returned{false};
    std::atomic<bool>       locked_during_readback{false};
};

void *take_the_lock(void *argument)
{
    OtherSession *const other = static_cast<OtherSession *>(argument);
    other->device->lock(other->state);
    other->locked_during_readback.store(!other->readback_returned.load());
    other->device->unlock();
    if (other->after == AfterLock::lose_device) static_cast<void>(other->device->lose());
    if (other->after == AfterLock::release_submits) other->hold->release();
    return nullptr;
}

class HeldCopy {
public:
    HeldCopy(av::D3d11HostDevice &device, const SubmitHold &hold) : device_(device), hold_(hold) { device_.lock(nullptr); }
    ~HeldCopy()
    {
        if (view_ != nullptr) view_->Release();
        if (staging_ != nullptr) staging_->Release();
        if (target_ != nullptr) target_->Release();
        hold_.release();
        device_.unlock();
    }
    HeldCopy(const HeldCopy &) = delete;
    HeldCopy &operator=(const HeldCopy &) = delete;

    bool start()
    {
        if (!make()) return false;
        hold_.hold();
        draw();
        device_.context()->Flush();
        return true;
    }

    bool record()
    {
        if (!make()) return false;
        draw();
        return true;
    }

    ID3D11Texture2D *staging() const { return staging_; }

private:
    bool make()
    {
        const D3D11_TEXTURE2D_DESC drawn = {size, size, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                            D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0u, 0u};
        const D3D11_TEXTURE2D_DESC read = {size, size, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                           D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u};
        if (FAILED(device_.device()->CreateTexture2D(&drawn, nullptr, &target_)) ||
            FAILED(device_.device()->CreateTexture2D(&read, nullptr, &staging_)) ||
            FAILED(device_.device()->CreateRenderTargetView(target_, nullptr, &view_)))
            return false;
        return true;
    }

    void draw()
    {
        const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
        device_.context()->ClearRenderTargetView(view_, red);
        device_.context()->CopyResource(staging_, target_);
    }

    av::D3d11HostDevice    &device_;
    const SubmitHold       &hold_;
    ID3D11Texture2D        *target_ = nullptr;
    ID3D11Texture2D        *staging_ = nullptr;
    ID3D11RenderTargetView *view_ = nullptr;
};

struct Readback {
    HRESULT                  result = E_FAIL;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    std::uint32_t            texel = 0u;
};

Readback read_held_copy(av::D3d11HostDevice &device, av::D3dBackend &reading, const SubmitHold &hold,
                        OtherSession &other)
{
    Readback  read;
    pthread_t taker;
    {
        HeldCopy copy(device, hold);
        device.context()->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        CHECK(copy.start());
        CHECK_EQ(pthread_create(&taker, nullptr, &take_the_lock, &other), 0);
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        read.result = av::D3dBackendProbe::map_when_copied(reading, copy.staging(), mapped);
        other.readback_returned.store(true);
        device.context()->IAGetPrimitiveTopology(&read.topology);
        if (SUCCEEDED(read.result)) {
            std::memcpy(&read.texel, mapped.pData, sizeof(read.texel));
            device.context()->Unmap(copy.staging(), 0u);
        }
    }
    pthread_join(taker, nullptr);
    return read;
}

template <typename Act>
class OnRefusal {
public:
    OnRefusal(const av::ByteLedger &vram, const av::ByteLedger &host, Act act)
        : done_(false), watcher_([this, &vram, &host, act, before = vram.refusals() + host.refusals()] {
              while (!done_.load() && vram.refusals() + host.refusals() == before) sched_yield();
              if (!done_.load()) act();
          })
    {
    }
    ~OnRefusal()
    {
        done_.store(true);
        watcher_.join();
    }
    OnRefusal(const OnRefusal &) = delete;
    OnRefusal &operator=(const OnRefusal &) = delete;

private:
    std::atomic<bool> done_;
    std::thread       watcher_;
};

struct WriteMap {
    HRESULT       result = E_FAIL;
    bool          refused = false;
    bool          same_memory = false;
    std::uint32_t marker = 0u;
};

constexpr std::uint32_t written_marker = 0x5a5a5a5au;

class LedgeredDevice {
public:
    explicit LedgeredDevice(av::LoaderHostApis &apis) : apis_(apis), index_(0u), device_(nullptr)
    {
        if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
        apis_.open();
        while (index_ < apis_.gpu_count() &&
               (apis_.d3d11_device(index_) == nullptr || apis_.vram_ledger(index_) == nullptr))
            index_++;
        if (index_ < apis_.gpu_count()) device_ = apis_.d3d11_device(index_);
        else std::fprintf(stderr, "no GPU here runs DXVK: nothing judged\n");
    }

    av::D3d11HostDevice *device() const { return device_; }
    av::VramLedger     &vram() const { return *apis_.vram_ledger(index_); }
    av::HostRamLedger  &host() const { return *apis_.host_ram_ledger(); }

private:
    av::LoaderHostApis  &apis_;
    std::uint32_t        index_;
    av::D3d11HostDevice *device_;
};

class SqueezedWriteMap {
public:
    explicit SqueezedWriteMap(const LedgeredDevice &ledgered) : ledgered_(ledgered) {}

    WriteMap while_the_gpu_reads(const SubmitHold &hold, ID3D11Resource *staging, ID3D11Resource *drawn)
    {
        av::VramLedger             &vram = ledgered_.vram();
        av::HostRamLedger          &host = ledgered_.host();
        ID3D11DeviceContext4 *const context = ledgered_.device()->context();
        WriteMap                    map;
        D3D11_MAPPED_SUBRESOURCE    first = {};
        CHECK_EQ(context->Map(staging, 0u, D3D11_MAP_WRITE, 0u, &first), S_OK);
        std::memcpy(first.pData, &written_marker, sizeof written_marker);
        context->Unmap(staging, 0u);
        hold.hold();
        context->CopyResource(drawn, staging);
        context->Flush();
        std::uint64_t            refusals = 0u;
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        {
            const av::MemorySqueeze squeeze(vram, host);
            refusals = vram.refusals() + host.refusals();
            LateRelease late(hold, 20u);
            OnRefusal   release(vram, host, [&hold] { hold.release(); });
            map.result = context->Map(staging, 0u, D3D11_MAP_WRITE, 0u, &mapped);
        }
        hold.release();
        map.refused = vram.refusals() + host.refusals() > refusals;
        if (SUCCEEDED(map.result)) {
            map.same_memory = mapped.pData == first.pData;
            std::memcpy(&map.marker, mapped.pData, sizeof map.marker);
            context->Unmap(staging, 0u);
        }
        return map;
    }

private:
    const LedgeredDevice &ledgered_;
};

constexpr std::uint32_t format_r32g32 = 16u;
constexpr std::uint32_t format_r32g32b32a32 = 2u;
constexpr std::uint32_t bind_vertex = 0x1u;
constexpr std::uint32_t bind_constant = 0x4u;
constexpr std::uint32_t topology_triangles = 4u;
constexpr std::uint32_t uncached_constant_bytes = 256u << 10u;
constexpr std::uint32_t most_uncached_slices = 4096u;
constexpr float         half_red[4] = {0.5f, 0.5f, 0.5f, 1.0f};
constexpr float         full_red[4] = {1.0f, 1.0f, 1.0f, 1.0f};

struct Vertex {
    float x, y;
    float r, g, b, a;
};

class TintedTriangle {
public:
    explicit TintedTriangle(av::D3dLoopback &wire) : wire_(wire) {}

    void make()
    {
        make_cleared_target(wire_, 1u, Float4{{0.0f, 0.0f, 1.0f, 1.0f}});
        ResourceDesc kept = {};
        kept.dimension = 3u;
        kept.width = size;
        kept.height = size;
        kept.depth_or_array = 1u;
        kept.mip_levels = 1u;
        kept.format = format_b8g8r8a8;
        kept.sample_count = 1u;
        CHECK(av_d3d_CreateResource(wire_, 8u, kept, 0u, 0u, 0u));
        const Vertex vertices[3] = {{-1.0f, -1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                    {-1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                    {0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f}};
        ResourceDesc buffer = {};
        buffer.dimension = 1u;
        buffer.width = sizeof(vertices);
        buffer.bind_flags = bind_vertex;
        CHECK(av_d3d_CreateResource(wire_, 3u, buffer, 0u, 0u, 0u));
        CHECK(av_d3d_UpdateSubresource(wire_, 3u, 0u, 0u, Box{}, 0u, 0u, 0u, vertices, sizeof(vertices)));
        buffer.width = uncached_constant_bytes;
        buffer.bind_flags = bind_constant;
        CHECK(av_d3d_CreateResource(wire_, 4u, buffer, 0u, 0u, 0u));
        tint(half_red);
    }

    void bind()
    {
        CHECK(av_d3d_CreateShader(wire_, 5u, 0u, triangle_vs::inputs_count, triangle_vs::inputs,
                                   triangle_vs::outputs_count, triangle_vs::outputs, 0u, nullptr, 0u, nullptr, 0u,
                                   nullptr, 0xffffffffu, triangle_vs::tokens, sizeof(triangle_vs::tokens)));
        CHECK(av_d3d_CreateShader(wire_, 6u, 4u, triangle_ps::inputs_count, triangle_ps::inputs,
                                   triangle_ps::outputs_count, triangle_ps::outputs, 0u, nullptr, 0u, nullptr, 0u,
                                   nullptr, 0xffffffffu, triangle_ps::tokens, sizeof(triangle_ps::tokens)));
        const InputElement elements[2] = {{0u, 0u, format_r32g32, 0u, 0u, 0u},
                                          {0u, 8u, format_r32g32b32a32, 0u, 0u, 1u}};
        CHECK(av_d3d_CreateInputLayout(wire_, 7u, 2u, elements));
        const std::uint32_t targets[1] = {2u};
        CHECK(av_d3d_SetRenderTargets(wire_, 1u, targets, 0u, 1u, 0u, nullptr));
        const Viewport viewport = {0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
        CHECK(av_d3d_SetViewports(wire_, 1u, &viewport));
        CHECK(av_d3d_SetInputLayout(wire_, 7u));
        const VertexBufferBinding binding = {3u, sizeof(Vertex), 0u};
        CHECK(av_d3d_SetVertexBuffers(wire_, 0u, 1u, &binding));
        CHECK(av_d3d_SetTopology(wire_, topology_triangles));
        CHECK(av_d3d_SetShader(wire_, 0u, 5u));
        CHECK(av_d3d_SetShader(wire_, 4u, 6u));
        const ConstantBufferBinding constants = {4u, 0u, 0u};
        CHECK(av_d3d_SetConstantBuffers(wire_, 4u, 0u, 1u, &constants));
    }

    void tint(const float (&colour)[4])
    {
        static std::uint8_t constants[uncached_constant_bytes];
        std::memcpy(constants, colour, sizeof colour);
        const Box whole = {0u, 0u, 0u, uncached_constant_bytes, 1u, 1u};
        CHECK(av_d3d_UpdateSubresource(wire_, 4u, 0u, 1u, whole, 0u, 0u, 0u, constants, sizeof constants));
    }

    void draw_and_keep()
    {
        CHECK(av_d3d_Draw(wire_, 3u, 0u));
        CHECK(av_d3d_CopyResource(wire_, 8u, 1u));
        CHECK(av_d3d_Flush11(wire_));
    }

private:
    av::D3dLoopback &wire_;
};

std::uint64_t logged_ms(const av::RecordingLog &sink, const char *logged)
{
    std::uint64_t waited_ms = 0u;
    for (std::uint32_t index = 0u; index < sink.lines(); index++) {
        const char *const at = std::strstr(sink.line(index), logged);
        if (at != nullptr) waited_ms = std::strtoull(at + std::strlen(logged), nullptr, 10);
    }
    return waited_ms;
}

class FlushOnlyOnRequest {
public:
    FlushOnlyOnRequest() : before_(std::getenv("DXVK_CONFIG"))
    {
        setenv("DXVK_CONFIG", "d3d11.reproducibleCommandStream = True", 1);
    }
    ~FlushOnlyOnRequest()
    {
        if (before_ != nullptr) setenv("DXVK_CONFIG", before_, 1);
        else unsetenv("DXVK_CONFIG");
    }
    FlushOnlyOnRequest(const FlushOnlyOnRequest &) = delete;
    FlushOnlyOnRequest &operator=(const FlushOnlyOnRequest &) = delete;

private:
    const char *before_;
};

void open_session(av::D3dLoopback &wire)
{
    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
}

}

TEST(d3d_device_loss_device, a_lost_device_wakes_every_session_answers_at_once_and_is_made_again)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held_first(first_backend, rig.log), held_second(second_backend, rig.log), held_third(third_backend, rig.log);
    av::D3dBackend &drawing = held_first.backend();
    av::D3dBackend &idle = held_second.backend();
    CHECK(drawing.initialize(first_shares, rig.imports, device));
    CHECK(idle.initialize(second_shares, rig.imports, device));
    Pad drawing_pad, idle_pad;
    drawing.bind_signal(&raise_pad, &drawing_pad);
    idle.bind_signal(&raise_pad, &idle_pad);
    av::D3dLoopback wire(drawing, rig.imports);
    make_cleared_target(wire, 1u, Float4{{0.0f, 0.0f, 1.0f, 1.0f}});
    std::uint32_t texel = 0u;
    CHECK_EQ(read_target(wire, texel), 0u);
    CHECK_EQ(texel, 0xff0000ffu);
    CHECK(!drawing.lost());
    CHECK(!idle.lost());
    const std::uint32_t drawn = settled(drawing_pad);
    CHECK(drawn >= 1u);

    if (!drawing.lose_device()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        drawing.shut_down();
        idle.shut_down();
        return;
    }
    CHECK_EQ(drawing_pad.raised.load(), drawn + 1u);
    CHECK_EQ(idle_pad.raised.load(), 1u);
    CHECK(drawing.lost());
    CHECK(idle.lost());
    CHECK(device->lost());
    const std::uint64_t asked = now_ms();
    CHECK_EQ(read_target(wire, texel), dxgi_error_device_removed);
    CHECK(now_ms() - asked < 1000u);
    static std::uint8_t pixels[size * size * 4u];
    CHECK(!device->read_image(1u, 1u, pixels, size * 4u, size, size));
    av::D3dBackend &next = held_third.backend();
    CHECK(!next.initialize(third_shares, rig.imports, device));
    CHECK(!device->renew(50u));
    drawing.shut_down();
    CHECK(!device->renew(50u));
    idle.shut_down();
    CHECK(device->renew(50u));
    CHECK(!device->lost());

    CHECK(next.initialize(third_shares, rig.imports, device));
    av::D3dLoopback again(next, rig.imports);
    make_cleared_target(again, 7u, Float4{{1.0f, 0.0f, 0.0f, 1.0f}});
    CHECK_EQ(read_target(again, texel), 0u);
    CHECK_EQ(texel, 0xffff0000u);
    CHECK(!next.lost());
    CHECK_EQ(again.refused(), 0u);
    next.shut_down();
}

TEST(d3d_device_loss_device, a_submission_dxvk_saw_fail_is_a_lost_device_and_its_map_returns)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held_first(first_backend, rig.log), held_second(second_backend, rig.log);
    av::D3dBackend &drawing = held_first.backend();
    av::D3dBackend &idle = held_second.backend();
    CHECK(drawing.initialize(first_shares, rig.imports, device));
    CHECK(idle.initialize(second_shares, rig.imports, device));
    Pad idle_pad;
    idle.bind_signal(&raise_pad, &idle_pad);
    av::D3dLoopback wire(drawing, rig.imports);
    make_cleared_target(wire, 1u, Float4{{0.0f, 1.0f, 0.0f, 1.0f}});
    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);

    device->lock(nullptr);
    const bool tripped = device->vulkan().table().lose();
    device->unlock();
    if (!tripped) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        drawing.shut_down();
        idle.shut_down();
        return;
    }
    CHECK(!device->lost());
    CHECK_EQ(idle_pad.raised.load(), 0u);

    Watchdog  dog;
    dog.seconds = 20u;
    pthread_t watcher;
    CHECK_EQ(pthread_create(&watcher, nullptr, &watch, &dog), 0);
    device->lock(nullptr);
    ID3D11Texture2D           *staging = nullptr;
    const D3D11_TEXTURE2D_DESC desc = {size, size, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                       D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u};
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &staging)));
    ID3D11Texture2D *target = nullptr;
    const D3D11_TEXTURE2D_DESC drawn = {size, size, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                        D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0u, 0u};
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&drawn, nullptr, &target)));
    device->context()->CopyResource(staging, target);
    device->context()->Flush();
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    const HRESULT            mapping = device->context()->Map(staging, 0u, D3D11_MAP_READ, 0u, &mapped);
    if (SUCCEEDED(mapping)) device->context()->Unmap(staging, 0u);
    target->Release();
    staging->Release();
    device->unlock();
    dog.done.store(true);
    pthread_join(watcher, nullptr);

    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK(removed != 0u);
    CHECK(drawing.lost());
    CHECK(device->lost());
    CHECK_EQ(idle_pad.raised.load(), 1u);
    CHECK(idle.lost());
    drawing.shut_down();
    idle.shut_down();
    CHECK(device->renew(1000u));
    CHECK(!device->lost());
}

// A device that does not answer within DXVK's submission timeout is declared lost, but it may still be running what
// was submitted: its command buffers stay alive until it has finished them, and a wait on a resource it uses returns.
TEST(d3d_device_loss_device, a_device_that_times_out_keeps_the_command_buffers_it_may_still_run_and_its_map_returns)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    const DeviceStall stalled(device->vulkan().table().device());
    if (!stalled.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    device->lock(nullptr);
    const D3D11_TEXTURE2D_DESC drawn = {size, size, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                        D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0u, 0u};
    const D3D11_TEXTURE2D_DESC read = {size, size, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                       D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u};
    ID3D11Texture2D *target = nullptr, *first = nullptr, *second = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&drawn, nullptr, &target)));
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&read, nullptr, &first)));
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&read, nullptr, &second)));
    device->context()->Flush();
    device->unlock();

    Watchdog  dog;
    dog.seconds = 20u;
    pthread_t watcher;
    CHECK_EQ(pthread_create(&watcher, nullptr, &watch, &dog), 0);
    stalled.stall();
    device->lock(nullptr);
    device->context()->CopyResource(first, target);
    device->context()->Flush();
    device->context()->CopyResource(second, target);
    device->context()->Flush();
    // The second list is finished after the first, so once its copy may be mapped the first was handled too
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(device->context()->Map(second, 0u, D3D11_MAP_READ, 0u, &mapped))) device->context()->Unmap(second, 0u);
    if (SUCCEEDED(device->context()->Map(first, 0u, D3D11_MAP_READ, 0u, &mapped))) device->context()->Unmap(first, 0u);
    device->unlock();
    dog.done.store(true);
    pthread_join(watcher, nullptr);
    CHECK(device->lost());
    CHECK_EQ(stalled.pending_resets(), 0u);
    stalled.resume();

    device->lock(nullptr);
    second->Release();
    first->Release();
    target->Release();
    device->unlock();
    CHECK(device->renew(1000u));
    CHECK(!device->lost());
}

// A copy a stalled device was declared lost over never ran, so the surface it read into holds what it held before.
TEST(d3d_device_loss_device, a_direct3d9_surface_read_whose_copy_the_lost_device_never_ran_answers_device_lost_with_no_pixels)
{
    using namespace av::d3d9proto;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    if (host_device(apis) == nullptr) return;
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    for (std::uint32_t index = 0u; index < apis.gpu_count() && device9 == nullptr; index++) {
        device11 = apis.d3d11_device(index);
        device9 = device11 != nullptr ? apis.d3d9_device(index) : nullptr;
    }
    if (device9 == nullptr) {
        std::fprintf(stderr, "no GPU here runs DXVK's d3d9: nothing judged\n");
        return;
    }
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    CHECK(backend.initialize(first_shares, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback     wire(backend, rig.imports);
    constexpr std::uint32_t device_id = 1u, target_id = 2u, render_target = 1u, a8r8g8b8 = 21u, clear_target = 0x1u;
    constexpr std::uint32_t red = 0xffff0000u, blue = 0xff0000ffu, d3derr_devicelost = 0x88760868u;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device_id, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, target_id, render_target, size, size, a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target_id, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t       width = 0u, height = 0u, format = 0u, pitch = 0u;
    std::uint64_t       written = 0u;
    CHECK(av_d3d9_ReadSurface9(wire, target_id, 0u, &hresult, &width, &height, &format, &pitch, pixels, sizeof(pixels),
                               &written));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(written, std::uint64_t{size} * size * 4u);

    IDirect3DDevice9 *const direct3d9 = av::D3d9SessionProbe::device(av::D3dBackendProbe::d3d9(backend));
    av::D3d9VulkanLane      lane;
    CHECK(direct3d9 != nullptr && lane.connect(direct3d9));
    const DeviceStall stalled(lane.table().device());
    if (!stalled.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        lane.release();
        backend.shut_down();
        return;
    }
    Watchdog  dog;
    dog.seconds = 20u;
    pthread_t watcher;
    CHECK_EQ(pthread_create(&watcher, nullptr, &watch, &dog), 0);
    stalled.stall();
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
    written = 1u;
    CHECK(av_d3d9_ReadSurface9(wire, target_id, 0u, &hresult, &width, &height, &format, &pitch, pixels, sizeof(pixels),
                               &written));
    dog.done.store(true);
    pthread_join(watcher, nullptr);
    CHECK_EQ(hresult, d3derr_devicelost);
    CHECK_EQ(written, 0u);
    CHECK(backend.lost());
    stalled.resume();
    lane.release();
    backend.shut_down();
}

TEST(d3d_device_loss_device, another_session_takes_the_device_lock_while_a_readback_waits_for_its_copy_and_the_copy_is_mapped_once_done)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    const SubmitHold hold(*device);
    if (!hold.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &reading = held.backend();
    CHECK(reading.initialize(first_shares, rig.imports, device));
    av::D3dLoopback wire(reading, rig.imports);
    open_session(wire);
    std::uint32_t level = 0u;
    OtherSession  other;
    other.device = device;
    other.state = device->make_state(level);
    other.hold = &hold;
    other.after = AfterLock::release_submits;
    CHECK(other.state != nullptr);
    Readback read;
    {
        const LateRelease late(hold, 20u);
        read = read_held_copy(*device, reading, hold, other);
    }

    CHECK(other.locked_during_readback.load());
    CHECK_EQ(read.result, S_OK);
    CHECK_EQ(read.texel, 0xffff0000u);
    CHECK_EQ(read.topology, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    device->forget_state(other.state);
    other.state->Release();
    reading.shut_down();
}

TEST(d3d_device_loss_device, a_readback_whose_copy_is_held_when_the_device_is_lost_fails_as_device_removed)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    const SubmitHold hold(*device);
    if (!hold.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &reading = held.backend();
    CHECK(reading.initialize(first_shares, rig.imports, device));
    av::D3dLoopback wire(reading, rig.imports);
    open_session(wire);
    std::uint32_t level = 0u;
    OtherSession  other;
    other.device = device;
    other.state = device->make_state(level);
    other.hold = &hold;
    other.after = AfterLock::lose_device;
    CHECK(other.state != nullptr);
    Readback read;
    {
        const LateRelease late(hold, 20u);
        read = read_held_copy(*device, reading, hold, other);
    }

    const char *const logged = "a readback's copy was not done when the device was lost, after ";
    CHECK(other.locked_during_readback.load());
    CHECK_EQ(static_cast<std::uint32_t>(read.result), dxgi_error_device_removed);
    CHECK_EQ(rig.sink.holding(logged), 1u);
    CHECK(logged_ms(rig.sink, logged) < 10000u);
    CHECK_EQ(read.topology, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    CHECK(device->lost());
    device->forget_state(other.state);
    other.state->Release();
    reading.shut_down();
    CHECK(device->renew(1000u));
    CHECK(!device->lost());
}

TEST(d3d_device_loss_device, a_readback_whose_copy_never_completes_on_a_device_not_lost_ends_after_the_backstop_as_still_drawing)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    const SubmitHold hold(*device);
    if (!hold.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &reading = held.backend();
    CHECK(reading.initialize(first_shares, rig.imports, device));
    av::D3dLoopback wire(reading, rig.imports);
    open_session(wire);
    std::uint32_t level = 0u;
    OtherSession  other;
    other.device = device;
    other.state = device->make_state(level);
    other.hold = &hold;
    CHECK(other.state != nullptr);
    Readback read;
    {
        const LateRelease late(hold, 30u);
        read = read_held_copy(*device, reading, hold, other);
    }

    const char *const logged = "a readback's copy was still not done after ";
    CHECK(other.locked_during_readback.load());
    CHECK_EQ(static_cast<std::uint32_t>(read.result), dxgi_error_was_still_drawing);
    CHECK_EQ(rig.sink.holding(logged), 1u);
    CHECK(logged_ms(rig.sink, logged) >= 10000u);
    CHECK_EQ(read.topology, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    CHECK(!device->lost());
    device->forget_state(other.state);
    other.state->Release();
    reading.shut_down();
}

TEST(d3d_device_loss_device, a_read_given_less_room_than_the_subresource_is_a_driver_fault_said_once_and_not_out_of_memory)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    CHECK(backend.initialize(first_shares, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    make_cleared_target(wire, 1u, Float4{{0.0f, 0.0f, 1.0f, 1.0f}});

    static std::uint8_t pixels[size * size * 4u];
    const char *const   logged = "a read the guest gave less room than the subresource holds";
    for (std::uint32_t attempt = 0u; attempt < 2u; attempt++) {
        std::uint32_t hresult = 0u, row_pitch = 0u, depth_pitch = 0u;
        std::uint64_t read = 1u;
        CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels) - 1u,
                                     &read));
        CHECK_EQ(hresult, dxgi_error_driver_internal_error);
        CHECK_EQ(read, std::uint64_t{0});
    }
    CHECK_EQ(rig.sink.holding(logged), 1u);
    std::uint32_t texel = 0u;
    CHECK_EQ(read_target(wire, texel), 0u);
    CHECK_EQ(texel, 0xff0000ffu);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(!backend.lost());
    backend.shut_down();
}

TEST(d3d_device_loss_device, a_write_map_of_a_staging_buffer_the_gpu_still_reads_waits_for_the_read_when_the_host_has_no_memory_for_a_new_copy)
{
    av::ExecutorLogRig   rig;
    av::LoaderHostApis   apis(rig.log);
    const LedgeredDevice ledgered(apis);
    av::D3d11HostDevice *const device = ledgered.device();
    if (device == nullptr) return;
    SqueezedWriteMap squeezed(ledgered);
    const SubmitHold hold(*device);
    if (!hold.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    device->lock(nullptr);
    constexpr UINT    bytes = 48u << 20u;
    D3D11_BUFFER_DESC desc = {bytes, D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, 0u, 0u};
    ID3D11Buffer     *staging = nullptr;
    ID3D11Buffer     *drawn = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateBuffer(&desc, nullptr, &staging)));
    desc = {bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0u, 0u, 0u};
    CHECK(SUCCEEDED(device->device()->CreateBuffer(&desc, nullptr, &drawn)));
    const WriteMap map = squeezed.while_the_gpu_reads(hold, staging, drawn);
    drawn->Release();
    staging->Release();
    device->unlock();
    CHECK(map.refused);
    CHECK_EQ(map.result, S_OK);
    CHECK(map.same_memory);
    CHECK_EQ(map.marker, written_marker);
    CHECK(!device->lost());
}

TEST(d3d_device_loss_device, a_write_map_of_a_staging_texture_the_gpu_still_reads_waits_for_the_read_when_the_host_has_no_memory_for_a_new_copy)
{
    av::ExecutorLogRig   rig;
    av::LoaderHostApis   apis(rig.log);
    const LedgeredDevice ledgered(apis);
    av::D3d11HostDevice *const device = ledgered.device();
    if (device == nullptr) return;
    SqueezedWriteMap squeezed(ledgered);
    const SubmitHold hold(*device);
    if (!hold.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    device->lock(nullptr);
    D3D11_TEXTURE2D_DESC desc = {4096u, 3072u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                 D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, 0u};
    ID3D11Texture2D *staging = nullptr;
    ID3D11Texture2D *drawn = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &staging)));
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0u;
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &drawn)));
    const WriteMap map = squeezed.while_the_gpu_reads(hold, staging, drawn);
    drawn->Release();
    staging->Release();
    device->unlock();
    CHECK(map.refused);
    CHECK_EQ(map.result, S_OK);
    CHECK(map.same_memory);
    CHECK_EQ(map.marker, written_marker);
    CHECK(!device->lost());
}

TEST(d3d_device_loss_device, a_constant_buffer_update_that_does_not_discard_waits_for_the_draw_that_reads_it_when_the_host_has_no_memory_for_a_new_copy)
{
    av::ExecutorLogRig   rig;
    av::LoaderHostApis   apis(rig.log);
    const LedgeredDevice ledgered(apis);
    av::D3d11HostDevice *const device = ledgered.device();
    if (device == nullptr) return;
    const SubmitHold hold(*device);
    if (!hold.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    av::VramLedger    &vram = ledgered.vram();
    av::HostRamLedger &host = ledgered.host();
    HeldBackend        held(first_backend, rig.log);
    av::SessionShares  unshared;
    CHECK(held.backend().initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(held.backend(), rig.imports);
    TintedTriangle  triangle(wire);
    triangle.make();
    triangle.bind();
    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    av::SliceFiller filler(*device, uncached_constant_bytes, most_uncached_slices);
    bool            filled = false;
    std::uint32_t   before = 0u, during = 0u, after = 0u;
    triangle.draw_and_keep();
    CHECK_EQ(read_target(wire, before, 8u), 0u);
    hold.hold();
    triangle.draw_and_keep();
    std::uint64_t refusals = 0u;
    {
        const av::MemorySqueeze squeeze(vram, host);
        filled = filler.fill();
        refusals = vram.refusals() + host.refusals();
        LateRelease late(hold, 20u);
        OnRefusal   release(vram, host, [&hold] { hold.release(); });
        triangle.tint(full_red);
    }
    hold.release();
    const bool counted = vram.refusals() + host.refusals() > refusals;
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK_EQ(read_target(wire, during, 8u), 0u);
    CHECK_EQ(read_target(wire, after), 0u);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK(filled);
    CHECK(counted);
    CHECK_EQ(removed, 0u);
    CHECK(!held.backend().lost());
    CHECK_EQ(before & 0xff00ffffu, 0xff000000u);
    CHECK((before >> 16u & 0xffu) >= 0x7fu && (before >> 16u & 0xffu) <= 0x80u);
    CHECK_EQ(during, before);
    CHECK_EQ(after, 0xffff0000u);
    held.backend().shut_down();
}

TEST(d3d_device_loss_device, a_constant_buffer_update_that_does_not_discard_and_waits_for_a_held_draw_returns_when_the_device_is_lost_and_its_session_sees_its_device_removed)
{
    av::ExecutorLogRig   rig;
    av::LoaderHostApis   apis(rig.log);
    const LedgeredDevice ledgered(apis);
    av::D3d11HostDevice *const device = ledgered.device();
    if (device == nullptr) return;
    const SubmitHold hold(*device);
    if (!hold.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    av::VramLedger    &vram = ledgered.vram();
    av::HostRamLedger &host = ledgered.host();
    HeldBackend        held(first_backend, rig.log), held_idle(second_backend, rig.log);
    av::SessionShares  unshared, idle_shares;
    CHECK(held.backend().initialize(unshared, rig.imports, device));
    CHECK(held_idle.backend().initialize(idle_shares, rig.imports, device));
    Pad idle_pad;
    held_idle.backend().bind_signal(&raise_pad, &idle_pad);
    av::D3dLoopback wire(held.backend(), rig.imports);
    TintedTriangle  triangle(wire);
    triangle.make();
    triangle.bind();
    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    av::SliceFiller   filler(*device, uncached_constant_bytes, most_uncached_slices);
    bool              filled = false;
    std::atomic<bool> tripped{false};
    std::atomic<bool> returned{false};
    std::atomic<bool> lost_during_update{false};
    triangle.draw_and_keep();
    // The held device retires nothing, so what it already ran is retired before the hold.
    filler.settle();
    hold.hold();
    triangle.draw_and_keep();
    std::uint64_t refusals = 0u;
    Watchdog      dog;
    dog.seconds = 15u;
    pthread_t watcher;
    {
        const av::MemorySqueeze squeeze(vram, host);
        filled = filler.fill();
        refusals = vram.refusals() + host.refusals();
        OnRefusal lose(vram, host, [device, &hold, &tripped, &returned, &lost_during_update] {
            lost_during_update.store(!returned.load());
            tripped.store(device->vulkan().table().lose());
            hold.release();
        });
        CHECK_EQ(pthread_create(&watcher, nullptr, &watch, &dog), 0);
        triangle.tint(full_red);
        returned.store(true);
        dog.done.store(true);
        pthread_join(watcher, nullptr);
    }
    hold.release();
    const bool counted = vram.refusals() + host.refusals() > refusals;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK(filled);
    CHECK(counted);
    CHECK(tripped.load());
    CHECK(lost_during_update.load());
    CHECK_EQ(removed, dxgi_error_device_reset);
    CHECK(held.backend().lost());
    CHECK(device->lost());
    CHECK_EQ(idle_pad.raised.load(), 1u);
    CHECK(held_idle.backend().lost());
    held.backend().shut_down();
    held_idle.backend().shut_down();
    CHECK(device->renew(1000u));
    CHECK(!device->lost());
}

constexpr std::uint32_t deferred_marker = 0x3c3c3c3cu;

class GpuWord {
public:
    explicit GpuWord(av::D3d11HostDevice &device) : device_(device), to_(nullptr)
    {
        const D3D11_BUFFER_DESC desc = {16u, D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u, 0u};
        CHECK(SUCCEEDED(device_.device()->CreateBuffer(&desc, nullptr, &to_)));
    }
    ~GpuWord()
    {
        if (to_ != nullptr) to_->Release();
    }
    GpuWord(const GpuWord &) = delete;
    GpuWord &operator=(const GpuWord &) = delete;

    std::uint32_t read(ID3D11Buffer *from)
    {
        const D3D11_BOX head = {0u, 0u, 0u, 16u, 1u, 1u};
        std::uint32_t   word = 0u;
        device_.context()->CopySubresourceRegion(to_, 0u, 0u, 0u, 0u, from, 0u, &head);
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (!SUCCEEDED(device_.context()->Map(to_, 0u, D3D11_MAP_READ, 0u, &mapped))) return word;
        std::memcpy(&word, mapped.pData, sizeof word);
        device_.context()->Unmap(to_, 0u);
        return word;
    }

private:
    av::D3d11HostDevice &device_;
    ID3D11Buffer        *to_;
};

TEST(d3d_device_loss_device, a_constant_buffer_update_that_does_not_discard_writes_to_the_copy_a_deferred_list_made_when_the_host_has_no_memory_for_a_new_copy)
{
    av::ExecutorLogRig   rig;
    av::LoaderHostApis   apis(rig.log);
    const LedgeredDevice ledgered(apis);
    av::D3d11HostDevice *const device = ledgered.device();
    if (device == nullptr) return;
    av::VramLedger    &vram = ledgered.vram();
    av::HostRamLedger &host = ledgered.host();
    av::SliceFiller    filler(*device, uncached_constant_bytes, most_uncached_slices);
    GpuWord            gpu(*device);
    static std::uint8_t bytes[uncached_constant_bytes];
    const D3D11_BOX     whole = {0u, 0u, 0u, uncached_constant_bytes, 1u, 1u};
    const D3D11_BUFFER_DESC desc = {uncached_constant_bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0u, 0u, 0u};
    ID3D11Buffer         *constants = nullptr;
    ID3D11DeviceContext  *deferred = nullptr;
    ID3D11DeviceContext1 *recorder = nullptr;
    ID3D11CommandList    *list = nullptr;
    device->lock(nullptr);
    CHECK(SUCCEEDED(device->device()->CreateBuffer(&desc, nullptr, &constants)));
    CHECK(SUCCEEDED(device->device()->CreateDeferredContext(0u, &deferred)));
    CHECK(SUCCEEDED(deferred->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void **>(&recorder))));
    std::memcpy(bytes, &deferred_marker, sizeof deferred_marker);
    recorder->UpdateSubresource1(constants, 0u, &whole, bytes, 0u, 0u, D3D11_COPY_DISCARD);
    CHECK(SUCCEEDED(recorder->FinishCommandList(FALSE, &list)));
    if (list != nullptr) device->context()->ExecuteCommandList(list, FALSE);
    device->context()->Flush();
    const std::uint32_t recorded = gpu.read(constants);
    static_cast<void>(device->refused_memory());
    device->unlock();
    bool          filled = false;
    std::uint64_t refusals = 0u;
    {
        const av::MemorySqueeze squeeze(vram, host);
        filled = filler.fill();
        refusals = vram.refusals() + host.refusals();
        device->lock(nullptr);
        std::memcpy(bytes, &written_marker, sizeof written_marker);
        device->context()->UpdateSubresource1(constants, 0u, &whole, bytes, 0u, 0u, 0u);
        device->unlock();
    }
    const bool counted = vram.refusals() + host.refusals() > refusals;
    device->lock(nullptr);
    const bool          skipped = device->refused_memory();
    const std::uint32_t landed = gpu.read(constants);
    if (list != nullptr) list->Release();
    recorder->Release();
    deferred->Release();
    constants->Release();
    device->unlock();
    CHECK(filled);
    CHECK(counted);
    CHECK(!skipped);
    CHECK_EQ(recorded, deferred_marker);
    CHECK_EQ(landed, written_marker);
    CHECK(!device->lost());
}

class CountedFlushes {
public:
    CountedFlushes(av::D3d11HostDevice &device, const SubmitHold &submits)
        : device_(device), submits_(submits), from_(nullptr), to_(nullptr)
    {
        D3D11_BUFFER_DESC desc = {16u, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0u, 0u, 0u};
        CHECK(SUCCEEDED(device_.device()->CreateBuffer(&desc, nullptr, &from_)));
        desc = {16u, D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u, 0u};
        CHECK(SUCCEEDED(device_.device()->CreateBuffer(&desc, nullptr, &to_)));
    }
    ~CountedFlushes()
    {
        if (to_ != nullptr) to_->Release();
        if (from_ != nullptr) from_->Release();
    }
    CountedFlushes(const CountedFlushes &) = delete;
    CountedFlushes &operator=(const CountedFlushes &) = delete;

    void pend() { device_.context()->CopyResource(to_, from_); }

    std::uint64_t settled()
    {
        pend();
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        CHECK(SUCCEEDED(device_.context()->Map(to_, 0u, D3D11_MAP_READ, 0u, &mapped)));
        device_.context()->Unmap(to_, 0u);
        return submits_.submitted();
    }

private:
    av::D3d11HostDevice &device_;
    const SubmitHold    &submits_;
    ID3D11Buffer        *from_;
    ID3D11Buffer        *to_;
};

TEST(d3d_device_loss_device, dynamic_texture_maps_that_get_no_memory_for_their_upload_buffer_do_not_count_toward_a_flush)
{
    av::ExecutorLogRig   rig;
    av::LoaderHostApis   apis(rig.log);
    const LedgeredDevice ledgered(apis);
    av::D3d11HostDevice *const device = ledgered.device();
    if (device == nullptr) return;
    const SubmitHold submits(*device);
    if (!submits.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    constexpr std::uint32_t textures = 256u;
    constexpr std::uint32_t failed_maps = 64u;
    device->lock(nullptr);
    const D3D11_TEXTURE2D_DESC desc = {512u, 512u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u}, D3D11_USAGE_DYNAMIC,
                                       D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0u};
    ID3D11Texture2D *made[textures] = {};
    for (ID3D11Texture2D *&texture : made) CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &texture)));
    ID3D11DeviceContext4 *const context = device->context();
    CountedFlushes flushes(*device, submits);
    std::uint32_t  failed = 0u;
    std::uint64_t  alone = 0u, around = 0u;
    {
        const av::MemorySqueeze squeeze(ledgered.vram(), ledgered.host());
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        while (failed < textures && SUCCEEDED(context->Map(made[failed], 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped)))
            failed++;
        const std::uint64_t first = flushes.settled();
        alone = flushes.settled() - first;
        const std::uint64_t before = flushes.settled();
        flushes.pend();
        for (std::uint32_t map = 0u; failed < textures && map < failed_maps; map++)
            CHECK(FAILED(context->Map(made[failed], 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped)));
        around = flushes.settled() - before;
    }
    for (std::uint32_t texture = 0u; texture < failed; texture++) context->Unmap(made[texture], 0u);
    for (ID3D11Texture2D *texture : made)
        if (texture != nullptr) texture->Release();
    device->unlock();
    CHECK(failed < textures);
    CHECK_EQ(around, alone);
    CHECK(!device->lost());
}

TEST(d3d_device_loss_device, a_readback_whose_copy_was_never_submitted_submits_it_when_dxvk_flushes_only_on_request)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    const FlushOnlyOnRequest flushes;
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    const SubmitHold hold(*device);
    if (!hold.loaded()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &reading = held.backend();
    CHECK(reading.initialize(first_shares, rig.imports, device));
    av::D3dLoopback wire(reading, rig.imports);
    open_session(wire);

    HRESULT       result = E_FAIL;
    std::uint32_t texel = 0u;
    std::uint64_t waited_ms = 0u;
    {
        HeldCopy copy(*device, hold);
        CHECK(copy.record());
        const std::uint64_t started = now_ms();
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        result = av::D3dBackendProbe::map_when_copied(reading, copy.staging(), mapped);
        waited_ms = now_ms() - started;
        if (SUCCEEDED(result)) {
            std::memcpy(&texel, mapped.pData, sizeof(texel));
            device->context()->Unmap(copy.staging(), 0u);
        }
    }

    CHECK_EQ(result, S_OK);
    CHECK_EQ(texel, 0xffff0000u);
    CHECK(waited_ms < 5000u);
    CHECK_EQ(rig.sink.holding("a readback's copy was still not done after "), 0u);
    reading.shut_down();
}

TEST(d3d_device_loss_device, what_was_shared_before_the_loss_opens_after_it)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    std::uint32_t gpu = 0u;
    while (apis.d3d11_device(gpu) != device) gpu++;
    av::HostShares         &shares = *apis.shares(gpu);
    constexpr std::uint64_t surface_key = 0x5100000000000011ull;
    constexpr std::uint64_t buffer_key = 0x5100000000000012ull;
    constexpr std::uint32_t misc_shared = 0x2u;
    HeldBackend     held_creator(first_backend, rig.log), held_opener(second_backend, rig.log);
    av::D3dBackend &creator = held_creator.backend(), &opener = held_opener.backend();
    first_shares.bind(shares, 1u, creator);
    CHECK(creator.initialize(first_shares, rig.imports, device));
    av::D3dLoopback made(creator, rig.imports);
    std::uint32_t   hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(made, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc surface = {};
    surface.dimension = 3u;
    surface.width = size;
    surface.height = size;
    surface.depth_or_array = 1u;
    surface.mip_levels = 1u;
    surface.format = format_b8g8r8a8;
    surface.sample_count = 1u;
    surface.bind_flags = bind_render_target;
    surface.misc_flags = misc_shared;
    CHECK(av_d3d_CreateResource(made, 1u, surface, surface_key, 0u, 0u));
    ViewDesc rtv = {};
    rtv.resource = 1u;
    rtv.format = format_b8g8r8a8;
    rtv.dimension = rtv_texture2d;
    CHECK(av_d3d_CreateRenderTargetView(made, 2u, rtv));
    CHECK(av_d3d_ClearRenderTargetView(made, 2u, Float4{{0.0f, 1.0f, 1.0f, 1.0f}}));
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    buffer.width = 256u;
    buffer.bind_flags = 0x8u;
    CHECK(av_d3d_CreateResource(made, 3u, buffer, buffer_key, 0u, 0u));
    std::uint32_t texel = 0u;
    CHECK_EQ(read_target(made, texel), 0u);
    CHECK_EQ(texel, 0xff00ffffu);
    if (!creator.lose_device()) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        first_shares.end();
        creator.shut_down();
        return;
    }
    first_shares.end();
    creator.shut_down();
    CHECK(device->renew(1000u));
    second_shares.bind(shares, 1u, opener);
    CHECK(opener.initialize(second_shares, rig.imports, device));
    av::D3dLoopback opening(opener, rig.imports);
    CHECK(av_d3d_CreateDevice11(opening, 1u, 0u, 0u, &hresult, &level));
    std::uint32_t found = 0u;
    ResourceDesc  opened = {};
    CHECK(av_d3d_OpenResource(opening, 5u, surface_key, 0u, &found, &opened));
    CHECK_EQ(found, 1u);
    CHECK_EQ(opened.width, size);
    CHECK_EQ(read_target(opening, texel, 5u), 0u);
    CHECK_EQ(texel, 0xff00ffffu);
    CHECK(av_d3d_OpenResource(opening, 6u, buffer_key, 0u, &found, &opened));
    CHECK_EQ(found, 1u);
    CHECK_EQ(opened.width, 256u);
    CHECK_EQ(opening.refused(), 0u);
    shares.release(1u, surface_key);
    shares.release(1u, buffer_key);
    second_shares.end();
    opener.shut_down();
    device->retire_shares();
}

namespace {

class IdleGate final : public av::ContextGate {
public:
    void enter() override {}
    void leave() override {}
    bool inside() const override { return true; }
};

}

TEST(carried_share, a_recorded_resource_is_made_again_as_it_was_and_marked_as_the_surface)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    IdleGate               gate;
    av::DxvkVulkanDevice   unconnected(gate);
    av::ExportableImages   images(unconnected, rig.log.d3d11());
    ID3D11Device5 *const   d3d11 = device->device();
    const D3D11_BUFFER_DESC buffer_desc = {256u, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0u, 0u, 0u};
    ID3D11Buffer           *buffer = nullptr;
    CHECK(SUCCEEDED(d3d11->CreateBuffer(&buffer_desc, nullptr, &buffer)));
    const D3D11_TEXTURE2D_DESC texture_desc = {size, size * 2u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                               D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0u, 0u};
    ID3D11Texture2D *texture = nullptr;
    CHECK(SUCCEEDED(d3d11->CreateTexture2D(&texture_desc, nullptr, &texture)));

    av::CarriedShare nothing(1u, 0x31u);
    CHECK(!nothing.record(nullptr, images));
    av::CarriedShare carried_buffer(1u, 0x32u), carried_texture(2u, 0x33u);
    CHECK(carried_buffer.record(buffer, images));
    CHECK(carried_texture.record(texture, images));
    CHECK(carried_texture.invariants_hold());
    CHECK_EQ(carried_texture.domain(), 2u);
    CHECK_EQ(carried_texture.id(), 0x33u);
    buffer->Release();
    texture->Release();

    IUnknown *const remade_buffer = carried_buffer.remake(d3d11, images);
    IUnknown *const remade_texture = carried_texture.remake(d3d11, images);
    CHECK(remade_buffer != nullptr);
    CHECK(remade_texture != nullptr);
    CHECK(nothing.remake(d3d11, images) == nullptr);
    CHECK(carried_texture.remake(nullptr, images) == nullptr);
    ID3D11Buffer *again_buffer = nullptr;
    CHECK(SUCCEEDED(remade_buffer->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void **>(&again_buffer))));
    D3D11_BUFFER_DESC read_buffer = {};
    again_buffer->GetDesc(&read_buffer);
    CHECK_EQ(read_buffer.ByteWidth, 256u);
    CHECK_EQ(read_buffer.BindFlags, static_cast<UINT>(D3D11_BIND_SHADER_RESOURCE));
    ID3D11Texture2D *again_texture = nullptr;
    CHECK(SUCCEEDED(remade_texture->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&again_texture))));
    D3D11_TEXTURE2D_DESC read_texture = {};
    again_texture->GetDesc(&read_texture);
    CHECK_EQ(read_texture.Width, size);
    CHECK_EQ(read_texture.Height, size * 2u);
    CHECK_EQ(static_cast<std::uint32_t>(read_texture.Format), format_b8g8r8a8);
    CHECK_EQ(av::SurfaceIdentity(static_cast<ID3D11DeviceChild *>(again_texture)).surface(), 0x33u);
    again_buffer->Release();
    again_texture->Release();
    remade_buffer->Release();
    remade_texture->Release();
}

TEST(d3d_device_loss_device, memory_whose_mapping_fails_is_freed_and_its_charge_given_back)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    std::uint32_t index = 0u;
    while (apis.d3d11_device(index) != device) index++;
    av::VramLedger *const    vram = apis.vram_ledger(index);
    av::HostRamLedger *const host = apis.host_ram_ledger();
    using FailNextMap = void (*)(VkDevice, VkDeviceSize);
    const VkDevice vulkan = device->vulkan().table().device();
    const auto     fail_next_map = reinterpret_cast<FailNextMap>(vkGetDeviceProcAddr(vulkan, "vkAvFailNextMapAV"));
    if (fail_next_map == nullptr) {
        std::fprintf(stderr, "the device-loss layer is not loaded: nothing judged\n");
        return;
    }
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    CHECK(backend.initialize(first_shares, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t   hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK(av_d3d_Finish11(wire, &removed));
    constexpr std::uint32_t buffer_bytes = 128u << 20u;
    constexpr std::uint64_t slack = std::uint64_t{16} << 20u;
    constexpr std::uint32_t usage_dynamic = 2u;
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    buffer.width = buffer_bytes;
    buffer.usage = usage_dynamic;
    buffer.bind_flags = bind_vertex;
    const std::uint64_t charged_before = vram->used() + host->used();
    fail_next_map(vulkan, buffer_bytes);
    CHECK(av_d3d_CreateResource(wire, 100u, buffer, 0u, 0u, 0u));
    CHECK(av_d3d_Finish11(wire, &removed));
    const std::uint64_t charged_after = vram->used() + host->used();
    std::fprintf(stderr, "charged before the create whose mapping failed: %llu, after: %llu\n",
                 static_cast<unsigned long long>(charged_before), static_cast<unsigned long long>(charged_after));
    CHECK_EQ(rig.sink.holding("the host made no resource 100 "), 1u);
    CHECK(charged_after <= charged_before + slack);
    CHECK(av_d3d_CreateResource(wire, 101u, buffer, 0u, 0u, 0u));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(rig.sink.holding("the host made no resource 101 "), 0u);
    CHECK(vram->used() + host->used() >= charged_after + buffer_bytes);
    backend.shut_down();
}
