#include "device/abi/av_executor.h"
#include "executor/executor_log.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "executor/shim/physical_device_identity.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

#include <vulkan/vulkan.h>

namespace {

// QEMU as libvirt starts it reaches no host display: neither DISPLAY nor WAYLAND_DISPLAY is set. Dropped before any
// driver loads, so the executor meets its drivers as a VM's process does.
struct Headless {
    Headless()
    {
        unsetenv("DISPLAY");
        unsetenv("WAYLAND_DISPLAY");
    }
};

const Headless headless;

constexpr std::uint32_t most_gpus = 16u;

// A CPU device need not run Direct3D; every GPU the host's Vulkan names as hardware must.
bool hardware(const std::uint8_t *uuid)
{
    VkApplicationInfo application = {};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.apiVersion = (1u << 22) | (1u << 12);
    VkInstanceCreateInfo created = {};
    created.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    created.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&created, nullptr, &instance) != VK_SUCCESS) return false;
    VkPhysicalDevice devices[most_gpus] = {};
    std::uint32_t    found = most_gpus;
    bool             named = false;
    if (vkEnumeratePhysicalDevices(instance, &found, devices) >= 0) {
        for (std::uint32_t index = 0u; index < found && index < most_gpus && !named; index++) {
            VkPhysicalDeviceProperties properties = {};
            vkGetPhysicalDeviceProperties(devices[index], &properties);
            named = av::PhysicalDeviceIdentity(instance, devices[index]).is(uuid) &&
                    properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU;
        }
    }
    vkDestroyInstance(instance, nullptr);
    return named;
}

}

// The GL display of each GPU opens before its Direct3D device. On NVIDIA 620 a GL handed a dma-buf as an OPAQUE_FD
// refuses it, and in a process with no X display the refusal leaves the driver's Vulkan unable to allocate
// device-local host-visible memory, so DXVK's first descriptor heap failed and the GPU lost Direct3D.
TEST(loader_host_apis_headless_device, an_executor_with_no_host_display_runs_direct3d_on_every_hardware_gpu)
{ const char *const directory = std::getenv("AV_D3D_PATH");
  char               runtime[512] = {};
  const int          written =
      directory != nullptr ? std::snprintf(runtime, sizeof runtime, "%s/libdxvk_d3d11.so", directory) : 0;
  // A path too long to check is taken as a runtime, so the checks below still judge it.
  if (directory == nullptr || (written >= 0 && static_cast<std::size_t>(written) < sizeof runtime && access(runtime, F_OK) != 0)) {
      std::fprintf(stderr, "AV_D3D_PATH names no Direct3D runtime: nothing judged\n");
      return;
  }
  av::RecordingLog   sink;
  av::ExecutorLog    log(sink);
  av::LoaderHostApis host(log);
  host.open();
  std::uint32_t judged = 0u;
  for (std::uint32_t index = 0u; index < host.gpu_count(); index++) {
      std::uint8_t uuid[16] = {};
      host.gpu_uuid(index, uuid);
      if (!hardware(uuid)) continue;
      judged++;
      CHECK((host.sub_apis(index) & AV_EXECUTOR_SUB_API_D3D) != 0u);
      CHECK(host.d3d11_device(index) != nullptr);
  }
  if (judged == 0u) std::fprintf(stderr, "no hardware GPU: nothing judged\n");
  host.close(); }
