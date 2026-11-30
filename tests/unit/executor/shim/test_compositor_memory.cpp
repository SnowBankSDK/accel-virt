#include "core/support/status.hpp"
#include "executor/shim/compositor_device.hpp"
#include "executor/shim/compositor_memory.hpp"
#include "harness/framework/test_registry.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

using av::Status;

namespace {

constexpr VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
constexpr VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
constexpr VkMemoryPropertyFlags coherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr VkMemoryPropertyFlags cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

constexpr std::uint8_t uuid[VK_UUID_SIZE] = {0x10u, 0x32u, 0x54u, 0x76u, 0x98u, 0xbau, 0xdcu, 0xfeu,
                                              0x01u, 0x23u, 0x45u, 0x67u, 0x89u, 0xabu, 0xcdu, 0xefu};

struct FakeGpu {
    VkPhysicalDeviceType             kind = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    VkPhysicalDeviceMemoryProperties memory = {};
    std::int64_t                     render_minor = -1;

    void add(VkMemoryPropertyFlags flags, std::uint32_t heap)
    {
        memory.memoryTypes[memory.memoryTypeCount++] = VkMemoryType{flags, heap};
    }
};

FakeGpu gpu;

FakeGpu without_snooped_memory(VkPhysicalDeviceType kind)
{ FakeGpu made;
  made.kind = kind;
  made.memory.memoryHeapCount = 1u;
  made.memory.memoryHeaps[0] = VkMemoryHeap{1ull << 30, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
  for (std::uint32_t pair = 0u; pair < 2u; pair++) {
      made.add(local | visible | coherent, 0u);
      made.add(local | visible | cached, 0u);
  }
  return made; }

FakeGpu with_snooped_memory(VkPhysicalDeviceType kind)
{ FakeGpu made;
  made.kind = kind;
  made.memory.memoryHeapCount = 2u;
  made.memory.memoryHeaps[0] = VkMemoryHeap{1ull << 30, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
  made.memory.memoryHeaps[1] = VkMemoryHeap{1ull << 30, 0u};
  made.add(local, 0u);
  made.add(visible | coherent, 1u);
  made.add(visible | coherent | cached, 1u);
  made.add(local | visible | coherent, 0u);
  return made; }

std::uint32_t write_combined_types(av::CompositorMemory &memory)
{ std::uint32_t types = 0u;
  for (std::uint32_t type = 0u; type < VK_MAX_MEMORY_TYPES; type++)
      if (memory.maps_coherently_write_combined(type)) types |= 1u << type;
  return types; }

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL fake_memory_properties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *properties)
{ *properties = gpu.memory; }

VKAPI_ATTR void VKAPI_CALL fake_properties(VkPhysicalDevice, VkPhysicalDeviceProperties *properties)
{ *properties = VkPhysicalDeviceProperties{};
  properties->deviceType = gpu.kind; }

VKAPI_ATTR void VKAPI_CALL fake_properties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{ properties->properties = VkPhysicalDeviceProperties{};
  properties->properties.deviceType = gpu.kind;
  for (auto *link = static_cast<VkBaseOutStructure *>(properties->pNext); link != nullptr; link = link->pNext)
      if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES) {
          std::memcpy(reinterpret_cast<VkPhysicalDeviceIDProperties *>(link)->deviceUUID, uuid, VK_UUID_SIZE);
      } else if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT) {
          auto *const drm = reinterpret_cast<VkPhysicalDeviceDrmPropertiesEXT *>(link);
          drm->hasRender = gpu.render_minor >= 0 ? VK_TRUE : VK_FALSE;
          drm->renderMinor = gpu.render_minor >= 0 ? gpu.render_minor : 0;
      } }

VKAPI_ATTR void VKAPI_CALL fake_entry() {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *, const VkAllocationCallbacks *,
                                                VkInstance *instance)
{ *instance = reinterpret_cast<VkInstance>(std::uintptr_t{0x30});
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance, std::uint32_t *count, VkPhysicalDevice *devices)
{ if (devices != nullptr && *count != 0u) devices[0] = reinterpret_cast<VkPhysicalDevice>(std::uintptr_t{0x40});
  *count = 1u;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo *, const VkAllocationCallbacks *,
                                              VkDevice *device)
{ *device = reinterpret_cast<VkDevice>(std::uintptr_t{0x50});
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks *) {}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{ if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_memory_properties);
  if (std::strcmp(name, "vkGetPhysicalDeviceProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_properties);
  if (std::strcmp(name, "vkGetPhysicalDeviceProperties2") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_properties2);
  return nullptr; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{ const char *const interop[] = {"vkGetMemoryFdKHR", "vkImportSemaphoreFdKHR", "vkGetSemaphoreFdKHR", "vkWaitSemaphores"};
  for (const char *const entry : interop)
      if (std::strcmp(entry, name) == 0) return &fake_entry;
  return nullptr; }

}

TEST(compositor_memory, an_integrated_gpu_without_snooped_memory_maps_its_uncached_coherent_types_write_combined)
{ gpu = without_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
  av::CompositorDevice device;
  CHECK(device.open(uuid, nullptr));
  av::CompositorMemory memory(device);
  CHECK_EQ(write_combined_types(memory), 0x5u);
  CHECK(!memory.maps_coherently(0u));
  CHECK(memory.maps_coherently(1u));
  CHECK(!memory.maps_coherently(2u));
  CHECK(memory.maps_coherently(3u)); }

TEST(compositor_memory, an_integrated_gpu_with_snooped_memory_maps_nothing_write_combined)
{ gpu = with_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
  av::CompositorDevice device;
  CHECK(device.open(uuid, nullptr));
  av::CompositorMemory memory(device);
  CHECK_EQ(write_combined_types(memory), 0u);
  CHECK(!memory.maps_coherently(1u));
  CHECK(memory.maps_coherently(2u));
  CHECK(!memory.maps_coherently(3u)); }

TEST(compositor_memory, a_discrete_gpu_maps_nothing_write_combined_with_or_without_snooped_memory)
{ const FakeGpu layouts[] = {without_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU),
                             with_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)};
  for (const FakeGpu &layout : layouts) {
      gpu = layout;
      av::CompositorDevice device;
      CHECK(device.open(uuid, nullptr));
      av::CompositorMemory memory(device);
      CHECK_EQ(write_combined_types(memory), 0u);
  }
  av::CompositorDevice device;
  CHECK(device.open(uuid, nullptr));
  av::CompositorMemory memory(device);
  CHECK(memory.maps_coherently(3u)); }

TEST(compositor_memory, a_device_that_is_not_open_maps_nothing_write_combined)
{ gpu = without_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
  av::CompositorDevice device;
  av::CompositorMemory memory(device);
  CHECK_EQ(write_combined_types(memory), 0u);
  CHECK(device.open(uuid, nullptr));
  CHECK_EQ(write_combined_types(memory), 0x5u);
  device.close();
  CHECK_EQ(write_combined_types(memory), 0u); }

TEST(compositor_memory, memory_is_made_snooped_only_through_the_render_node_of_an_open_device)
{ gpu = without_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
  gpu.render_minor = 4000;
  const int fd = memfd_create("compositor memory", MFD_CLOEXEC);
  av::CompositorDevice device;
  av::CompositorMemory memory(device);
  CHECK_EQ(device.table().render_minor(), -1);
  CHECK_STATUS(memory.snoop(fd), Status::not_supported);
  CHECK(device.open(uuid, nullptr));
  CHECK_EQ(device.table().render_minor(), 4000);
  CHECK_STATUS(memory.snoop(fd), Status::not_supported);
  CHECK_STATUS(memory.snoop(-1), Status::invalid_parameter);
  device.close();
  CHECK_EQ(device.table().render_minor(), -1);
  gpu.render_minor = -1;
  CHECK(device.open(uuid, nullptr));
  CHECK_EQ(device.table().render_minor(), -1);
  CHECK_STATUS(memory.snoop(fd), Status::not_supported);
  ::close(fd); }
