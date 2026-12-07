#include "core/log/driver_log.hpp"
#include "device/abi/av_executor.h"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/vulkan/vulkan_backend.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

using av::VulkanBackend;
using HandleKind = av::vkproto::HandleKind;

namespace {

constexpr std::uint64_t instance = 0x100u;
constexpr std::uint64_t physical = 0x200u;
constexpr std::uint64_t device = 0x300u;
constexpr std::uint64_t page = 4096u;
constexpr std::uint32_t most_frees = 8u;

struct MemoryDriver {
    std::uint64_t next = 0xA000u;
    std::uint32_t imports = 0u;
    std::uint32_t frees = 0u;
    std::uint64_t freed[most_frees] = {};
};

MemoryDriver driver;

template <typename H>
H as_handle(std::uint64_t raw)
{ H handle = VK_NULL_HANDLE;
  std::memcpy(&handle, &raw, sizeof handle);
  return handle; }

class Rig {
public:
    Rig() : sink_(), lines_(sink_, "vulkan: "), backend_(lines_), fd_(memfd_create("share", 0))
    { driver = MemoryDriver{};
      CHECK(fd_ >= 0 && ftruncate(fd_, static_cast<off_t>(page)) == 0);
      backend_.made(HandleKind::instance, instance);
      backend_.made_through(instance);
      backend_.made(HandleKind::physical_device, physical);
      backend_.made_through(0u);
      VkDeviceCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
      VkDevice made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(backend_.on_vkCreateDevice(as_handle<VkPhysicalDevice>(physical), &create, nullptr, &made)),
               static_cast<int>(VK_SUCCESS));
      backend_.made_through(physical);
      backend_.made(HandleKind::device, device);
      backend_.made_through(0u); }
    ~Rig()
    { backend_.shut_down();
      if (fd_ >= 0) close(fd_); }

    std::uint64_t import()
    { std::uint64_t made = 0u;
      std::uint64_t detail = 0u;
      if (!backend_.import_object(AV_SHARED_MEMORY, AV_SHARED_HANDLE_DMA_BUF, fd_, page, av::SharedImageShape(), device,
                                  made, detail))
          return 0u;
      return made; }

    // As the generated server does: the entry, then the handle ends.
    void free_memory(std::uint64_t memory)
    { backend_.on_vkFreeMemory(as_handle<VkDevice>(device), as_handle<VkDeviceMemory>(memory), nullptr);
      backend_.ended(memory); }

    VulkanBackend    &backend() { return backend_; }
    av::RecordingLog &sink() { return sink_; }

private:
    av::RecordingLog sink_;
    av::DriverLog    lines_;
    VulkanBackend    backend_;
    int              fd_;
};

}

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *,
                                                VkDeviceMemory *memory)
{ for (auto *link = static_cast<const VkBaseInStructure *>(info->pNext); link != nullptr; link = link->pNext)
      if (link->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR) {
          driver.imports++;
          close(reinterpret_cast<const VkImportMemoryFdInfoKHR *>(link)->fd);
      }
  driver.next += 0x10u;
  *memory = as_handle<VkDeviceMemory>(driver.next);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks *)
{ std::uint64_t raw = 0u;
  std::memcpy(&raw, &memory, sizeof raw);
  if (driver.frees < most_frees) driver.freed[driver.frees] = raw;
  driver.frees++; }

VKAPI_ATTR VkResult VKAPI_CALL vkGetMemoryFdPropertiesKHR(VkDevice, VkExternalMemoryHandleTypeFlagBits, int,
                                                          VkMemoryFdPropertiesKHR *properties)
{ properties->memoryTypeBits = 1u;
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *properties)
{ *properties = VkPhysicalDeviceMemoryProperties{};
  properties->memoryTypeCount = 1u;
  properties->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  properties->memoryTypes[0].heapIndex = 0u;
  properties->memoryHeapCount = 1u;
  properties->memoryHeaps[0].size = 8ull << 30;
  properties->memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{ if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&vkGetPhysicalDeviceMemoryProperties);
  return nullptr; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{ if (std::strcmp(name, "vkFreeMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&vkFreeMemory);
  if (std::strcmp(name, "vkAllocateMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&vkAllocateMemory);
  if (std::strcmp(name, "vkGetMemoryFdPropertiesKHR") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&vkGetMemoryFdPropertiesKHR);
  return nullptr; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures *features)
{ *features = {};
  features->robustBufferAccess = VK_TRUE; }

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char *, uint32_t *count,
                                                                    VkExtensionProperties *)
{ *count = 0u;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo *, const VkAllocationCallbacks *,
                                              VkDevice *out)
{ *out = as_handle<VkDevice>(device);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks *) {}
VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance, const VkAllocationCallbacks *) {}
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice) { return VK_SUCCESS; }

}

TEST(vulkan_share_memory, memory_imported_from_a_share_is_freed_only_by_closing_the_share_and_only_once)
{ Rig rig;
  const std::uint64_t imported = rig.import();
  CHECK(imported != 0u);
  CHECK_EQ(driver.imports, 1u);
  rig.free_memory(imported);
  CHECK_EQ(driver.frees, 0u);
  CHECK(rig.backend().knows_handle(imported));
  CHECK(rig.sink().holding("an open share holds was freed with vkFreeMemory; refused"));
  rig.backend().release_object(AV_SHARED_MEMORY, imported, 0u);
  CHECK_EQ(driver.frees, 1u);
  CHECK_EQ(driver.freed[0], imported);
  CHECK(!rig.backend().knows_handle(imported));
  rig.backend().release_object(AV_SHARED_MEMORY, imported, 0u);
  CHECK_EQ(driver.frees, 1u); }

TEST(vulkan_share_memory, memory_the_guest_allocated_itself_is_still_freed_by_vkFreeMemory)
{ Rig rig;
  const std::uint64_t imported = rig.import();
  rig.backend().release_object(AV_SHARED_MEMORY, imported, 0u);
  CHECK_EQ(driver.frees, 1u);
  rig.backend().made_through(device);
  rig.backend().made(HandleKind::device_memory, imported);
  rig.backend().made_through(0u);
  rig.free_memory(imported);
  CHECK_EQ(driver.frees, 2u);
  CHECK_EQ(driver.freed[1], imported);
  CHECK(!rig.backend().knows_handle(imported));
  CHECK(!rig.sink().holding("refused")); }
