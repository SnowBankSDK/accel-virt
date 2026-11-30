#include "executor/shim/vulkan_device_table.hpp"
#include "harness/framework/test_registry.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>

namespace {

constexpr VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
constexpr VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
constexpr VkMemoryPropertyFlags coherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr VkMemoryPropertyFlags cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

struct FakeGpu {
    VkPhysicalDeviceType             kind = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    VkPhysicalDeviceMemoryProperties memory = {};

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

bool load(av::VulkanDeviceTable &table)
{ return table.load(reinterpret_cast<VkInstance>(std::uintptr_t{0x30}),
                    reinterpret_cast<VkPhysicalDevice>(std::uintptr_t{0x40}),
                    reinterpret_cast<VkDevice>(std::uintptr_t{0x50})); }

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL fake_memory_properties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *properties)
{ *properties = gpu.memory; }

VKAPI_ATTR void VKAPI_CALL fake_properties(VkPhysicalDevice, VkPhysicalDeviceProperties *properties)
{ *properties = VkPhysicalDeviceProperties{};
  properties->deviceType = gpu.kind; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{ if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_memory_properties);
  if (std::strcmp(name, "vkGetPhysicalDeviceProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_properties);
  return nullptr; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *)
{ return nullptr; }

}

TEST(vulkan_device_table, a_gpu_with_a_host_visible_coherent_cached_type_snoops_host_memory_integrated_or_discrete)
{ const VkPhysicalDeviceType kinds[] = {VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU};
  for (const VkPhysicalDeviceType kind : kinds) {
      gpu = with_snooped_memory(kind);
      av::VulkanDeviceTable table;
      CHECK(load(table));
      CHECK_EQ(table.integrated(), kind == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
      CHECK(table.snoops_host_memory());
  } }

TEST(vulkan_device_table, a_gpu_whose_coherent_types_are_uncached_and_cached_types_incoherent_does_not_snoop_host_memory)
{ const VkPhysicalDeviceType kinds[] = {VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU};
  for (const VkPhysicalDeviceType kind : kinds) {
      gpu = without_snooped_memory(kind);
      av::VulkanDeviceTable table;
      CHECK(load(table));
      CHECK_EQ(table.integrated(), kind == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
      CHECK(!table.snoops_host_memory());
  } }

TEST(vulkan_device_table, a_coherent_cached_type_the_host_cannot_see_is_not_snooped_host_memory)
{ gpu = without_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
  gpu.add(local | coherent | cached, 0u);
  av::VulkanDeviceTable table;
  CHECK(load(table));
  CHECK(!table.snoops_host_memory());
  gpu.memory.memoryTypes[gpu.memory.memoryTypeCount - 1u].propertyFlags |= visible;
  CHECK(load(table));
  CHECK(table.snoops_host_memory()); }

TEST(vulkan_device_table, a_table_that_is_not_loaded_snoops_nothing)
{ gpu = with_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
  av::VulkanDeviceTable table;
  CHECK(!table.snoops_host_memory());
  CHECK(load(table));
  CHECK(table.snoops_host_memory());
  table.forget();
  CHECK(!table.snoops_host_memory()); }
