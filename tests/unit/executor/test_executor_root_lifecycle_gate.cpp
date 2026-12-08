#include "device/abi/av_executor.h"
#include "executor/context_session.hpp"
#include "executor/executor_root.hpp"
#include "executor/host_lifecycle_gate.hpp"
#include "executor/vulkan/vulkan_backend.hpp"
#include "harness/executor/executor_root_probe.hpp"
#include "harness/executor/mock_host_apis.hpp"
#include "harness/executor/root_under_test.hpp"
#include "harness/framework/test_registry.hpp"

#include <vulkan/vulkan.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>

using av::ContextSession;
using av::ExecutorRootProbe;
using av::HostLifecycleGate;
using av::MockHostApis;
using av::RootUnderTest;
using av::Status;
using av::VulkanBackend;

namespace {

constexpr std::uint8_t intel[16] = {0x86, 0x80, 0xa6, 0x46, 0x0c, 0, 0, 0, 0, 0x02, 0, 0, 0, 0, 0, 0};
constexpr std::uint8_t nvidia[16] = {0x7b, 0x7a, 0xd2, 0xc5, 0x42, 0x19, 0x8c, 0x80,
                                     0xc4, 0xfd, 0xa6, 0x4b, 0x87, 0x75, 0xae, 0xdb};
constexpr std::uint64_t refuse_after_ns = 1000000u;
constexpr std::uintptr_t physical = 0x200u;

std::atomic<std::uint32_t> driver_creates{0u};

VkResult create_device(VulkanBackend &backend)
{ VkDeviceCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  VkPhysicalDevice on = VK_NULL_HANDLE;
  std::memcpy(&on, &physical, sizeof on);
  VkDevice made = VK_NULL_HANDLE;
  return backend.on_vkCreateDevice(on, &create, nullptr, &made); }

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t *count,
                                                                    VkQueueFamilyProperties *properties)
{ constexpr uint32_t offered = 1u;
  if (properties == nullptr) {
      *count = offered;
      return;
  }
  if (*count > offered) *count = offered;
  for (uint32_t family = 0u; family < *count; family++)
      properties[family] = VkQueueFamilyProperties{VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT, 1u, 0u, {1u, 1u, 1u}}; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures *features)
{ *features = {}; }

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char *, uint32_t *count,
                                                                    VkExtensionProperties *)
{ *count = 0u;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo *, const VkAllocationCallbacks *,
                                              VkDevice *)
{ driver_creates++;
  return VK_ERROR_INITIALIZATION_FAILED; }

}

TEST(executor_root_lifecycle_gate, a_vulkan_session_creates_devices_inside_its_own_gpus_gate_and_none_while_another_holds_it)
{ MockHostApis apis;
  apis.add_gpu(intel, AV_EXECUTOR_SUB_API_VULKAN);
  apis.add_gpu(nvidia, AV_EXECUTOR_SUB_API_VULKAN);
  HostLifecycleGate intel_gate(refuse_after_ns);
  HostLifecycleGate nvidia_gate(refuse_after_ns);
  apis.give_lifecycle_gate(0u, &intel_gate);
  apis.give_lifecycle_gate(1u, &nvidia_gate);
  CHECK(apis.lifecycle_gate(0u) == &intel_gate);
  CHECK(apis.lifecycle_gate(1u) == &nvidia_gate);
  RootUnderTest held;
  CHECK_STATUS(held->initialize(apis), Status::ok);
  ContextSession *const session = held.open(AV_EXECUTOR_SUB_API_VULKAN, nvidia);
  CHECK(session != nullptr);
  if (session == nullptr) return;
  VulkanBackend &backend = ExecutorRootProbe(*held).vulkan_of(*session);
  driver_creates = 0u;

  CHECK(intel_gate.enter());
  CHECK_EQ(static_cast<int>(create_device(backend)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  intel_gate.leave();
  CHECK_EQ(driver_creates.load(), 1u);
  CHECK_EQ(nvidia_gate.entries(), 1u);
  CHECK_EQ(nvidia_gate.refusals(), 0u);
  CHECK_EQ(intel_gate.entries(), 1u);

  CHECK(nvidia_gate.enter());
  VkResult    refused = VK_SUCCESS;
  std::thread creator([&] { refused = create_device(backend); });
  creator.join();
  nvidia_gate.leave();
  CHECK_EQ(static_cast<int>(refused), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(driver_creates.load(), 1u);
  CHECK_EQ(nvidia_gate.refusals(), 1u);
  CHECK_EQ(intel_gate.refusals(), 0u);

  CHECK_EQ(static_cast<int>(create_device(backend)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(driver_creates.load(), 2u);
  CHECK_EQ(nvidia_gate.entries(), 3u);

  held->close(session);
  ExecutorRootProbe(*held).settle(); }
