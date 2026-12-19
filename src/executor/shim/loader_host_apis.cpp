#include "executor/shim/loader_host_apis.hpp"

#include "core/trace/function_scope.hpp"
#include "device/host/env_setting.hpp"
#include "executor/executor_log.hpp"
#include "device/abi/av_executor.h"
#include "core/platform/thread_lock_hold.hpp"
#include "executor/shim/physical_device_identity.hpp"

#include <string.h>
#include <vulkan/vulkan.h>

namespace av {

// AV_TEST_HOST_GPU pins the executor to one host GPU (its Vulkan UUID as hex), so a pinned run opens no
// device on any other GPU, the one driving the desktop included.
LoaderHostApis::LoaderHostApis(ExecutorLog &log) : LoaderHostApis(log, EnvSetting("AV_TEST_HOST_GPU").text())
{
    AV_SCOPE("LoaderHostApis::LoaderHostApis");
}

LoaderHostApis::LoaderHostApis(ExecutorLog &log, const char *pinned_gpu)
    : pin_(pinned_gpu), instance_(nullptr), uuids_{}, sub_apis_{}, opencl_devices_{},
      lifecycles_(), gl_displays_{}, d3d_runtime_(), d3d11_devices_{}, d3d12_devices_{}, d3d9_devices_{}, heap_(), surfaces_{},
      shares_{}, ledgers_{}, rules_{}, gauge_(), host_ram_(), vram_gate_(*this, heap_, log.sessions()), reopen_lock_(), reopened_{}, count_(0u), opened_(false)
{
    AV_SCOPE("LoaderHostApis::LoaderHostApis");
    host_ram_.watch(&gauge_);
    for (ObjectStorage<HostShares> &shares : shares_) static_cast<void>(shares.construct(heap_, log.shares()));
    for (ObjectStorage<D3d11HostDevice> &device : d3d11_devices_) static_cast<void>(device.construct(log.d3d11()));
    for (ObjectStorage<D3d12HostDevice> &device : d3d12_devices_) static_cast<void>(device.construct(log.d3d12()));
    for (ObjectStorage<SharedSurfaces> &surfaces : surfaces_) static_cast<void>(surfaces.construct(heap_));
    for (uint32_t i = 0u; i < HostGpuSet::max_gpus; i++)
        static_cast<void>(exporters_[i].construct(compositors_[i]));
}

LoaderHostApis::~LoaderHostApis()
{
    AV_SCOPE("LoaderHostApis::~LoaderHostApis");
    close();
    for (ObjectStorage<SharedSurfaces> &surfaces : surfaces_) surfaces.destroy();
    for (ObjectStorage<HostShares> &shares : shares_) shares.destroy();
    for (ObjectStorage<CompositorMemory> &exporter : exporters_) exporter.destroy();
    for (ObjectStorage<D3d12HostDevice> &device : d3d12_devices_) device.destroy();
    for (ObjectStorage<D3d11HostDevice> &device : d3d11_devices_) device.destroy();
}

void LoaderHostApis::open()
{
    AV_SCOPE("LoaderHostApis::open");
    if (opened_) return;
    opened_ = true;
    enumerate();
}

void LoaderHostApis::enumerate()
{
    AV_SCOPE("LoaderHostApis::enumerate");
    VkApplicationInfo application = {};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.pApplicationName = "av-executor";
    application.apiVersion = (1u << 22) | (1u << 12);
    VkInstanceCreateInfo instance = {};
    instance.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance.pApplicationInfo = &application;

    VkInstance handle = VK_NULL_HANDLE;
    if (vkCreateInstance(&instance, nullptr, &handle) != VK_SUCCESS) return;
    instance_ = handle;

    VkPhysicalDevice devices[HostGpuSet::max_gpus];
    uint32_t found = HostGpuSet::max_gpus;
    if (vkEnumeratePhysicalDevices(handle, &found, devices) < 0) return;
    if (found > HostGpuSet::max_gpus) found = HostGpuSet::max_gpus;

    uint32_t kept = 0u;
    for (uint32_t at = 0u; at < found; at++) {
        const PhysicalDeviceIdentity identity(handle, devices[at]);
        if (!pin_.admits(identity.uuid().raw())) continue;
        const uint32_t i = kept++;
        uuids_[i] = identity.uuid();
        render_minors_[i] = identity.render_minor();
        sub_apis_[i] = AV_EXECUTOR_SUB_API_VULKAN;
        VkPhysicalDeviceMemoryProperties memory = {};
        vkGetPhysicalDeviceMemoryProperties(devices[at], &memory);
        rules_[i].learn(memory);
        ledgers_[i].learn(rules_[i].video_bytes());
        VkPhysicalDeviceProperties properties = {};
        vkGetPhysicalDeviceProperties(devices[at], &properties);
        // An integrated GPU's device memory and a CPU device's are the host's RAM: what the guest takes there the VM's host
        // budget pays for.
        if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ||
            properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
            ledgers_[i].share_host_ram(&host_ram_);
        else
            ledgers_[i].spill_to(&host_ram_);
        static_cast<void>(drivers_[i].find(uuids_[i].raw()));
        budgets_[i].bind(devices[at], rules_[i]);
        ledgers_[i].follow(&budgets_[i]);
        if (opencl_devices_[i].find(uuids_[i].raw())) sub_apis_[i] |= AV_EXECUTOR_SUB_API_OPENCL;
        HostLifecycleGate *const gate = lifecycles_.add(uuids_[i].raw(), identity.driver());
        if (compositors_[i].open(uuids_[i].raw(), gate))
            static_cast<void>(sources_[i].construct(exporters_[i].object(), heap_, rules_[i]));
        if (gate != nullptr && gl_displays_[i].open(uuids_[i].raw(), *gate)) {
            sub_apis_[i] |= AV_EXECUTOR_SUB_API_OPENGL;
            gl_displays_[i].learn_dma_buf_driver(identity.dma_buf_driver());
        }
    }
    count_ = kept;
    if (d3d_runtime_.open()) {
        d3d_runtime_.give_vram_gate(vram_gate_.abi());
        static_cast<void>(d3d_runtime_.give_lifecycle_gates(lifecycles_.abi()));
        for (uint32_t i = 0u; i < kept; i++)
            if (d3d11_devices_[i].object().open(d3d_runtime_, uuids_[i].raw(), shares_[i].object())) {
                sub_apis_[i] |= AV_EXECUTOR_SUB_API_D3D;
                if (compositors_[i].opened()) d3d11_devices_[i].object().use_compositor(&compositors_[i]);
                if (gl_displays_[i].open())
                    d3d11_devices_[i].object().lay_out_for(&gl_displays_[i].texture_modifiers());
                if (d3d12_devices_[i].object().open(d3d_runtime_, uuids_[i].raw()))
                    d3d11_devices_[i].object().pair(&d3d12_devices_[i].object());
                static_cast<void>(d3d9_devices_[i].open(d3d_runtime_, uuids_[i].raw()));
            }
    }
}

void LoaderHostApis::close()
{
    AV_SCOPE("LoaderHostApis::close");
    for (uint32_t i = 0u; i < count_; i++)
        if (sources_[i].constructed()) sources_[i].object().release_aliases();
    close_direct3d();
    for (uint32_t i = 0u; i < count_; i++) {
        gl_displays_[i].close();
        sources_[i].destroy();
        compositors_[i].close();
        opencl_devices_[i].forget();
        drivers_[i].forget();
    }
    if (instance_ != nullptr) vkDestroyInstance(static_cast<VkInstance>(instance_), nullptr);
    instance_ = nullptr;
    opened_ = false;
    count_ = 0u;
}

void LoaderHostApis::close_direct3d()
{
    AV_SCOPE("LoaderHostApis::close_direct3d");
    for (uint32_t i = 0u; i < count_; i++) {
        d3d11_devices_[i].object().lay_out_for(nullptr);
        d3d12_devices_[i].object().close();
        d3d9_devices_[i].close();
        d3d11_devices_[i].object().close();
        d3d11_devices_[i].object().use_compositor(nullptr);
    }
}

uint32_t LoaderHostApis::gpu_count()
{
    AV_SCOPE("LoaderHostApis::gpu_count");
    return count_;
}

void LoaderHostApis::gpu_uuid(uint32_t index, uint8_t *out)
{
    AV_SCOPE("LoaderHostApis::gpu_uuid");
    if (index >= count_ || out == nullptr) return;
    memcpy(out, uuids_[index].raw(), DeviceUuid::bytes);
}

int32_t LoaderHostApis::render_minor(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::render_minor");
    return index < count_ ? render_minors_[index] : -1;
}

uint32_t LoaderHostApis::sub_apis(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::sub_apis");
    return index < count_ ? sub_apis_[index] : 0u;
}

VramLedger *LoaderHostApis::vram_ledger(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::vram_ledger");
    return index < count_ ? &ledgers_[index] : nullptr;
}

const MemoryBudgetRule *LoaderHostApis::memory_rule(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::memory_rule");
    return index < count_ ? &rules_[index] : nullptr;
}

ClFreedMemory *LoaderHostApis::cl_freed(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::cl_freed");
    return index < count_ ? &cl_freed_[index] : nullptr;
}

HostRamLedger *LoaderHostApis::host_ram_ledger()
{
    AV_SCOPE("LoaderHostApis::host_ram_ledger");
    return &host_ram_;
}

HostLifecycleGate *LoaderHostApis::lifecycle_gate(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::lifecycle_gate");
    return index < count_ ? lifecycles_.of(uuids_[index].raw()) : nullptr;
}

PFN_vkGetInstanceProcAddr LoaderHostApis::vulkan_driver(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::vulkan_driver");
    return index < count_ ? drivers_[index].entry() : nullptr;
}

const VramGate &LoaderHostApis::vram_gate() const
{
    AV_SCOPE("LoaderHostApis::vram_gate");
    return vram_gate_;
}

HostMemorySource *LoaderHostApis::memory_source(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::memory_source");
    return index < count_ && sources_[index].constructed() ? &sources_[index].object() : nullptr;
}

const GlDisplay *LoaderHostApis::gl_display(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::gl_display");
    return index < count_ && gl_displays_[index].open() ? &gl_displays_[index] : nullptr;
}

const OpenClDevice *LoaderHostApis::opencl_device(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::opencl_device");
    return index < count_ && opencl_devices_[index].device() != nullptr ? &opencl_devices_[index] : nullptr;
}

D3d11HostDevice *LoaderHostApis::d3d11_device(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::d3d11_device");
    return index < count_ && d3d11_devices_[index].object().placed() ? &d3d11_devices_[index].object() : nullptr;
}

D3d9HostDevice *LoaderHostApis::d3d9_device(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::d3d9_device");
    return index < count_ && d3d9_devices_[index].opened() ? &d3d9_devices_[index] : nullptr;
}

D3d12HostDevice *LoaderHostApis::d3d12_device(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::d3d12_device");
    if (index >= count_) return nullptr;
    D3d12HostDevice &device = d3d12_devices_[index].object();
    if (device.placed()) return &device;
    if (!d3d11_devices_[index].object().placed()) return nullptr;
    constexpr uint32_t most_reopens = 8u;
    const ThreadLockHold held(reopen_lock_);
    if (device.placed()) return &device;
    if (reopened_[index] >= most_reopens) return nullptr;
    reopened_[index]++;
    if (!device.open(d3d_runtime_, uuids_[index].raw())) return nullptr;
    d3d11_devices_[index].object().pair(&device);
    return &device;
}

SharedSurfaces *LoaderHostApis::surfaces(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::surfaces");
    return index < count_ ? &surfaces_[index].object() : nullptr;
}

HostShares *LoaderHostApis::shares(uint32_t index)
{
    AV_SCOPE("LoaderHostApis::shares");
    return index < count_ ? &shares_[index].object() : nullptr;
}

}
