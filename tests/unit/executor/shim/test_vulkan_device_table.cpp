#include "device/abi/av_executor.h"
#include "executor/owned_fd.hpp"
#include "executor/sharing/driver_uuids.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "executor/shim/vulkan_device_table.hpp"
#include "harness/executor/payload_of.hpp"
#include "harness/framework/test_registry.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {

constexpr VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
constexpr VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
constexpr VkMemoryPropertyFlags coherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr VkMemoryPropertyFlags cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

constexpr std::uint8_t our_driver[VK_UUID_SIZE] = {0x4Eu, 0x56u, 0x01u, 0x02u};
constexpr std::uint8_t our_device[VK_UUID_SIZE] = {0x47u, 0x50u, 0x55u, 0x30u};
constexpr std::uint8_t their_driver[VK_UUID_SIZE] = {0x4Du, 0x45u, 0x53u, 0x41u};
constexpr std::uint8_t their_device[VK_UUID_SIZE] = {0x47u, 0x50u, 0x55u, 0x31u};

struct FakeGpu {
    VkPhysicalDeviceType             kind = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    VkPhysicalDeviceMemoryProperties memory = {};
    std::uint8_t                     driver_uuid[VK_UUID_SIZE] = {};
    std::uint8_t                     device_uuid[VK_UUID_SIZE] = {};
    VkResult                         import_answer = VK_SUCCESS;
    std::uint32_t                    semaphore_imports = 0u;
    std::uint32_t                    memory_imports = 0u;
    VkExternalMemoryHandleTypeFlagBits imported_as = VkExternalMemoryHandleTypeFlagBits{};
    std::uint32_t                    imported_type = ~0u;

    void name(const std::uint8_t *driver, const std::uint8_t *device)
    {
        std::memcpy(driver_uuid, driver, VK_UUID_SIZE);
        std::memcpy(device_uuid, device, VK_UUID_SIZE);
    }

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

VKAPI_ATTR void VKAPI_CALL fake_properties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{ for (auto *link = static_cast<VkBaseOutStructure *>(properties->pNext); link != nullptr; link = link->pNext)
      if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES) {
          auto *const identity = reinterpret_cast<VkPhysicalDeviceIDProperties *>(link);
          std::memcpy(identity->driverUUID, gpu.driver_uuid, VK_UUID_SIZE);
          std::memcpy(identity->deviceUUID, gpu.device_uuid, VK_UUID_SIZE);
      } }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{ if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_memory_properties);
  if (std::strcmp(name, "vkGetPhysicalDeviceProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_properties);
  if (std::strcmp(name, "vkGetPhysicalDeviceProperties2") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_properties2);
  return nullptr; }

// A driver takes the descriptor of an import it accepts, and leaves the one of an import it refuses.
VKAPI_ATTR VkResult VKAPI_CALL fake_import_semaphore(VkDevice, const VkImportSemaphoreFdInfoKHR *info)
{ gpu.semaphore_imports++;
  if (gpu.import_answer == VK_SUCCESS) ::close(info->fd);
  return gpu.import_answer; }

VKAPI_ATTR VkResult VKAPI_CALL fake_semaphore_fd(VkDevice, const VkSemaphoreGetFdInfoKHR *, int *fd)
{ *fd = ::memfd_create("semaphore", MFD_CLOEXEC);
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL fake_memory_fd(VkDevice, const VkMemoryGetFdInfoKHR *, int *fd)
{ *fd = ::memfd_create("memory", MFD_CLOEXEC);
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL fake_allocate(VkDevice, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *,
                                             VkDeviceMemory *memory)
{ for (auto *link = static_cast<const VkBaseInStructure *>(info->pNext); link != nullptr; link = link->pNext)
      if (link->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR) {
          const auto *const imported = reinterpret_cast<const VkImportMemoryFdInfoKHR *>(link);
          gpu.memory_imports++;
          gpu.imported_as = imported->handleType;
          gpu.imported_type = info->memoryTypeIndex;
          ::close(imported->fd);
      }
  *memory = reinterpret_cast<VkDeviceMemory>(std::uintptr_t{0x7700});
  return VK_SUCCESS; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{ if (std::strcmp(name, "vkImportSemaphoreFdKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_import_semaphore);
  if (std::strcmp(name, "vkGetSemaphoreFdKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_semaphore_fd);
  if (std::strcmp(name, "vkGetMemoryFdKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_memory_fd);
  if (std::strcmp(name, "vkAllocateMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_allocate);
  return nullptr; }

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

namespace {

const VkSemaphore semaphore = reinterpret_cast<VkSemaphore>(std::uintptr_t{0x6600});

bool open_descriptor(int fd) { return ::fcntl(fd, F_GETFD) != -1; }

void named_gpu()
{ gpu = with_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
  gpu.name(our_driver, our_device); }

}

TEST(vulkan_device_table, learns_the_driver_and_device_uuids_its_physical_device_reports_and_forgets_them)
{ named_gpu();
  av::VulkanDeviceTable table;
  CHECK(!table.uuids().known());
  CHECK(load(table));
  CHECK(table.uuids().same(av::DriverUuids(our_driver, our_device)));
  CHECK(!table.uuids().same(av::DriverUuids(our_driver, their_device)));
  table.forget();
  CHECK(!table.uuids().known()); }

TEST(vulkan_device_table, a_semaphore_payload_it_exports_carries_its_driver_and_device)
{ named_gpu();
  av::VulkanDeviceTable table;
  CHECK(load(table));
  av::SharedPayload payload;
  CHECK(table.semaphore_payload(semaphore, payload));
  CHECK_EQ(payload.handle_kind(), AV_SHARED_HANDLE_OPAQUE_FD);
  CHECK(payload.opaque_for(av::DriverUuids(our_driver, our_device)) >= 0);
  CHECK_EQ(payload.opaque_for(av::DriverUuids(our_driver, their_device)), -1);
  CHECK_EQ(payload.dma_buf(), -1); }

TEST(vulkan_device_table, a_memory_payload_it_exports_is_a_dma_buf_and_never_an_opaque_payload)
{ named_gpu();
  av::VulkanDeviceTable table;
  CHECK(load(table));
  av::SharedPayload payload;
  CHECK(table.memory_payload(reinterpret_cast<VkDeviceMemory>(std::uintptr_t{0x7100}), payload));
  CHECK_EQ(payload.handle_kind(), AV_SHARED_HANDLE_DMA_BUF);
  CHECK(payload.dma_buf() >= 0);
  CHECK_EQ(payload.opaque_for(av::DriverUuids(our_driver, our_device)), -1); }

TEST(vulkan_device_table, a_semaphore_payload_of_another_driver_or_device_never_reaches_the_driver)
{ named_gpu();
  av::VulkanDeviceTable table;
  CHECK(load(table));
  const int shared = ::memfd_create("payload", MFD_CLOEXEC);
  const av::OwnedFd held(shared);
  const av::PayloadOf other_device(AV_SHARED_HANDLE_OPAQUE_FD, shared, av::DriverUuids(our_driver, their_device));
  const av::PayloadOf other_driver(AV_SHARED_HANDLE_OPAQUE_FD, shared, av::DriverUuids(their_driver, our_device));
  const av::PayloadOf unnamed(AV_SHARED_HANDLE_OPAQUE_FD, shared);
  const av::PayloadOf dma_buf(AV_SHARED_HANDLE_DMA_BUF, shared, av::DriverUuids(our_driver, our_device));
  CHECK(!table.import_semaphore_payload(semaphore, other_device));
  CHECK(!table.import_semaphore_payload(semaphore, other_driver));
  CHECK(!table.import_semaphore_payload(semaphore, unnamed));
  CHECK(!table.import_semaphore_payload(semaphore, dma_buf));
  CHECK_EQ(gpu.semaphore_imports, 0u);
  const av::PayloadOf ours(AV_SHARED_HANDLE_OPAQUE_FD, shared, av::DriverUuids(our_driver, our_device));
  CHECK(table.import_semaphore_payload(semaphore, ours));
  CHECK_EQ(gpu.semaphore_imports, 1u);
  CHECK(open_descriptor(static_cast<const av::SharedPayload &>(ours).opaque_for(av::DriverUuids(our_driver, our_device)))); }

TEST(vulkan_device_table, a_payload_the_driver_refuses_stays_with_the_share_for_the_next_importer)
{ named_gpu();
  gpu.import_answer = VK_ERROR_INVALID_EXTERNAL_HANDLE;
  av::VulkanDeviceTable table;
  CHECK(load(table));
  av::SharedPayload payload;
  CHECK(table.semaphore_payload(semaphore, payload));
  CHECK(!table.import_semaphore_payload(semaphore, payload));
  CHECK_EQ(gpu.semaphore_imports, 1u);
  CHECK(open_descriptor(payload.opaque_for(table.uuids())));
  gpu.import_answer = VK_SUCCESS;
  CHECK(table.import_semaphore_payload(semaphore, payload));
  CHECK_EQ(gpu.semaphore_imports, 2u); }

TEST(vulkan_device_table, opaque_memory_of_another_driver_or_device_never_reaches_the_driver)
{ named_gpu();
  av::VulkanDeviceTable table;
  CHECK(load(table));
  const int shared = ::memfd_create("payload", MFD_CLOEXEC);
  const av::OwnedFd held(shared);
  VkDeviceMemory    memory = VK_NULL_HANDLE;
  constexpr std::uint32_t every_type = 0xFu;
  CHECK(!table.import_payload(av::PayloadOf(AV_SHARED_HANDLE_OPAQUE_FD, shared, av::DriverUuids(their_driver, their_device)),
                              4096u, every_type, nullptr, memory));
  CHECK(!table.import_payload(av::PayloadOf(AV_SHARED_HANDLE_DMA_BUF, shared, av::DriverUuids(our_driver, our_device)),
                              4096u, every_type, nullptr, memory));
  CHECK(memory == VK_NULL_HANDLE);
  CHECK_EQ(gpu.memory_imports, 0u);
  CHECK(table.import_payload(av::PayloadOf(AV_SHARED_HANDLE_OPAQUE_FD, shared, av::DriverUuids(our_driver, our_device)),
                             4096u, 1u << 2, nullptr, memory));
  CHECK(memory != VK_NULL_HANDLE);
  CHECK_EQ(gpu.memory_imports, 1u);
  CHECK(gpu.imported_as == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT);
  CHECK_EQ(gpu.imported_type, 2u);
  CHECK(open_descriptor(shared)); }

TEST(vulkan_device_table, a_driver_that_names_no_uuids_takes_no_opaque_payload_not_even_an_unnamed_one)
{ gpu = with_snooped_memory(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
  av::VulkanDeviceTable table;
  CHECK(load(table));
  CHECK(!table.uuids().known());
  const int shared = ::memfd_create("payload", MFD_CLOEXEC);
  const av::OwnedFd held(shared);
  CHECK(!table.import_semaphore_payload(semaphore, av::PayloadOf(AV_SHARED_HANDLE_OPAQUE_FD, shared)));
  av::SharedPayload exported;
  CHECK(table.semaphore_payload(semaphore, exported));
  CHECK(!table.import_semaphore_payload(semaphore, exported));
  CHECK_EQ(gpu.semaphore_imports, 0u); }

TEST(vulkan_device_table, a_table_that_is_not_loaded_imports_and_exports_no_payload)
{ named_gpu();
  av::VulkanDeviceTable table;
  av::SharedPayload     payload;
  CHECK(!table.semaphore_payload(semaphore, payload));
  CHECK(!table.memory_payload(reinterpret_cast<VkDeviceMemory>(std::uintptr_t{0x7100}), payload));
  CHECK(!payload.held());
  const int shared = ::memfd_create("payload", MFD_CLOEXEC);
  const av::OwnedFd held(shared);
  VkDeviceMemory memory = VK_NULL_HANDLE;
  const av::PayloadOf ours(AV_SHARED_HANDLE_OPAQUE_FD, shared, av::DriverUuids(our_driver, our_device));
  CHECK(!table.import_semaphore_payload(semaphore, ours));
  CHECK(!table.import_payload(ours, 4096u, 1u, nullptr, memory));
  CHECK_EQ(gpu.semaphore_imports, 0u);
  CHECK_EQ(gpu.memory_imports, 0u); }
