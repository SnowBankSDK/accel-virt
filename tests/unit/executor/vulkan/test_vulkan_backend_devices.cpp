#include "core/log/driver_log.hpp"
#include "executor/host_gpu.hpp"
#include "executor/import_table.hpp"
#include "executor/vulkan/vulkan_backend.hpp"
#include "harness/executor/vulkan_backend_probe.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"
#include "harness/platform/mock_platform.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>
#include <stdlib.h>

using av::VulkanBackend;
using av::VulkanBackendProbe;
using HandleKind = av::vkproto::HandleKind;

namespace {

constexpr std::uint32_t most_physicals = 4u;
constexpr std::uint32_t most_devices = 16u;
constexpr std::uint32_t most_geometries = 16u;

// One physical device of the fake driver: its own instance, ray limits and capabilities. A query naming a physical
// device whose instance was destroyed is counted, as the loader reading the freed instance would be. `extended` is
// whether its instance and its devices answer the extension commands the entry point tests call.
struct Physical {
    std::uint64_t handle;
    std::uint64_t instance;
    std::uint64_t geometries;
    std::uint32_t invocations;
    bool          imports;
    bool          losable;
    bool          extended;
    bool          gone;
};

struct Driver {
    Physical      physicals[most_physicals] = {{0x200u, 0x100u, 8u, 64u, true, true, true, false},
                                               {0x210u, 0x110u, 64u, 1u << 20u, false, true, false, false},
                                               {0x220u, 0x120u, 64u, 1u << 20u, true, false, true, false},
                                               {0x230u, 0x130u, 8u, 64u, true, true, false, false}};
    std::uint64_t devices[most_devices] = {};
    std::uint64_t made_on[most_devices] = {};
    std::uint32_t made = 0u;
    std::uint64_t lost[most_devices] = {};
    std::uint32_t losses = 0u;
    std::uint32_t asked_of_gone = 0u;
    std::uint64_t diagnosed_on = 0u;
    std::uint64_t described = 0u;
    std::uint32_t builds = 0u;
    std::uint64_t created_on = 0u;
    std::uint64_t created_with = 0u;
    std::uint64_t next_object = 0x7000u;
    std::uint32_t creating = 0u;
    std::uint64_t reused = 0u;
    std::uint32_t answers = 0u;
    std::uint64_t answered_on = 0u;
    std::uint64_t resolved_through = 0u;
    std::uint32_t device_entries_asked_of_instances = 0u;
    PFN_vkGetInstanceProcAddr loaded_alone = nullptr;
    bool                      loading_asked = false;
};

Driver driver;

template <typename H>
H as_handle(std::uint64_t raw)
{ H handle = VK_NULL_HANDLE;
  std::memcpy(&handle, &raw, sizeof handle);
  return handle; }

template <typename H>
std::uint64_t as_number(H handle)
{ std::uint64_t raw = 0u;
  std::memcpy(&raw, &handle, sizeof handle);
  return raw; }

Physical *physical_named(std::uint64_t handle)
{ for (Physical &physical : driver.physicals)
      if (physical.handle == handle) return &physical;
  return nullptr; }

Physical &touched(VkPhysicalDevice named)
{ Physical *const physical = physical_named(as_number(named));
  CHECK(physical != nullptr);
  if (physical == nullptr) return driver.physicals[0];
  if (physical->gone) driver.asked_of_gone++;
  return *physical; }

Physical *instance_named(std::uint64_t instance)
{ for (Physical &physical : driver.physicals)
      if (physical.instance == instance) return &physical;
  return nullptr; }

// The newest device of that handle, as a handle the driver handed out again names its latest device.
Physical *made_on(VkDevice device)
{ for (std::uint32_t at = driver.made; at > 0u; at--)
      if (driver.devices[at - 1u] == as_number(device)) return physical_named(driver.made_on[at - 1u]);
  return nullptr; }

std::uint64_t external_types(const void *next, VkStructureType kind)
{ for (auto *link = static_cast<const VkBaseInStructure *>(next); link != nullptr; link = link->pNext) {
      if (link->sType != kind) continue;
      if (kind == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO)
          return reinterpret_cast<const VkExternalMemoryBufferCreateInfo *>(link)->handleTypes;
      return reinterpret_cast<const VkExternalMemoryImageCreateInfo *>(link)->handleTypes;
  }
  return 0u; }

VKAPI_ATTR void VKAPI_CALL fake_lose(VkDevice device)
{ if (driver.losses < most_devices) driver.lost[driver.losses] = as_number(device);
  driver.losses++; }

VKAPI_ATTR VkResult VKAPI_CALL fake_fd_properties(VkDevice, VkExternalMemoryHandleTypeFlagBits, int,
                                                  VkMemoryFdPropertiesKHR *properties)
{ properties->memoryTypeBits = 1u;
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL fake_build(VkCommandBuffer, uint32_t, const VkAccelerationStructureBuildGeometryInfoKHR *,
                                      const VkAccelerationStructureBuildRangeInfoKHR *const *)
{ driver.builds++; }

VKAPI_ATTR void VKAPI_CALL fake_build_sizes(VkDevice, VkAccelerationStructureBuildTypeKHR,
                                            const VkAccelerationStructureBuildGeometryInfoKHR *, const uint32_t *,
                                            VkAccelerationStructureBuildSizesInfoKHR *sizes)
{ sizes->accelerationStructureSize = 0u;
  sizes->buildScratchSize = 0u;
  sizes->updateScratchSize = 0u; }

VKAPI_ATTR void VKAPI_CALL fake_sample_grid(VkPhysicalDevice physical, VkSampleCountFlagBits,
                                            VkMultisamplePropertiesEXT *properties)
{ touched(physical);
  driver.answers++;
  driver.answered_on = as_number(physical);
  properties->maxSampleLocationGridSize = {2u, 2u}; }

VKAPI_ATTR VkResult VKAPI_CALL fake_operation_result(VkDevice device, VkDeferredOperationKHR)
{ driver.answers++;
  driver.answered_on = as_number(device);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL fake_logic_op(VkCommandBuffer recording, VkLogicOp)
{ driver.answers++;
  driver.answered_on = as_number(recording); }

bool device_entry_named(const char *name)
{ return std::strcmp(name, "vkGetDeferredOperationResultKHR") == 0 || std::strcmp(name, "vkCmdSetLogicOpEXT") == 0; }

bool lost(std::uint64_t device)
{ for (std::uint32_t at = 0u; at < driver.losses && at < most_devices; at++)
      if (driver.lost[at] == device) return true;
  return false; }

class Rig {
public:
    Rig() : platform_(), imports_(platform_), sink_(), lines_(sink_, "vulkan: "), backend_(lines_), gpu_()
    { driver = Driver{}; }
    ~Rig() { backend_.shut_down(); }

    // An instance, its physical device and a device on it, named as the generated server names what the driver made.
    VkDevice device_on(std::uint32_t index)
    { driver.physicals[index].gone = false;
      name_instance(index);
      const Physical         &physical = driver.physicals[index];
      const float             priority = 1.0f;
      VkDeviceQueueCreateInfo queues = {};
      queues.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
      queues.queueFamilyIndex = 0u;
      queues.queueCount = 1u;
      queues.pQueuePriorities = &priority;
      VkDeviceCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
      create.queueCreateInfoCount = 1u;
      create.pQueueCreateInfos = &queues;
      VkDevice made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(backend_.on_vkCreateDevice(as_handle<VkPhysicalDevice>(physical.handle), &create,
                                                           nullptr, &made)),
               static_cast<int>(VK_SUCCESS));
      backend_.made_through(physical.handle);
      backend_.made(HandleKind::device, as_number(made));
      backend_.made_through(0u);
      return made; }

    // An instance the backend asks the driver for, then names with its physical device.
    void create_instance(std::uint32_t index)
    { driver.physicals[index].gone = false;
      driver.creating = index;
      VkInstanceCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
      VkInstance made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(backend_.on_vkCreateInstance(&create, nullptr, &made)), static_cast<int>(VK_SUCCESS));
      CHECK_EQ(as_number(made), driver.physicals[index].instance);
      name_instance(index); }

    void sample_grid(std::uint32_t index)
    { VkMultisamplePropertiesEXT properties = {};
      properties.sType = VK_STRUCTURE_TYPE_MULTISAMPLE_PROPERTIES_EXT;
      backend_.on_vkGetPhysicalDeviceMultisamplePropertiesEXT(as_handle<VkPhysicalDevice>(driver.physicals[index].handle),
                                                              VK_SAMPLE_COUNT_4_BIT, &properties); }

    VkResult operation_result(VkDevice device)
    { return backend_.on_vkGetDeferredOperationResultKHR(device, as_handle<VkDeferredOperationKHR>(0x5100u)); }

    void destroy_device(VkDevice device)
    { backend_.on_vkDestroyDevice(device, nullptr);
      backend_.ended(as_number(device)); }

    void destroy_instance(std::uint32_t index)
    { backend_.on_vkDestroyInstance(as_handle<VkInstance>(driver.physicals[index].instance), nullptr);
      backend_.ended(driver.physicals[index].instance); }

    // A command buffer of the device and a structure it made, for builds to be recorded into.
    VkCommandBuffer recorder(VkDevice device, std::uint64_t structure)
    { const std::uint64_t pool = as_number(device) + 0x10u;
      const std::uint64_t buffer = as_number(device) + 0x20u;
      backend_.made_through(as_number(device));
      backend_.made(HandleKind::command_pool, pool);
      backend_.made_through(pool);
      backend_.made(HandleKind::command_buffer, buffer);
      backend_.made_through(0u);
      CHECK(VulkanBackendProbe(backend_).addresses().note_structure(as_number(device), structure, 4096u));
      return as_handle<VkCommandBuffer>(buffer); }

    // A bottom-level build of the given number of geometries, none with a primitive, so it reads no address.
    void build(VkCommandBuffer recording, std::uint64_t structure, std::uint32_t geometries)
    { VkAccelerationStructureGeometryKHR             shapes[most_geometries] = {};
      VkAccelerationStructureBuildRangeInfoKHR       ranges[most_geometries] = {};
      for (VkAccelerationStructureGeometryKHR &shape : shapes) {
          shape.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
          shape.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
      }
      VkAccelerationStructureBuildGeometryInfoKHR info = {};
      info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
      info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
      info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
      info.dstAccelerationStructure = as_handle<VkAccelerationStructureKHR>(structure);
      info.geometryCount = geometries;
      info.pGeometries = shapes;
      const VkAccelerationStructureBuildRangeInfoKHR *each[1] = {ranges};
      backend_.on_vkCmdBuildAccelerationStructuresKHR(recording, 1u, &info, each); }

    VkResult allocate(VkDevice device)
    { VkMemoryAllocateInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
      info.allocationSize = 4096u;
      info.memoryTypeIndex = 0u;
      VkDeviceMemory memory = VK_NULL_HANDLE;
      return backend_.on_vkAllocateMemory(device, &info, nullptr, &memory); }

    VkResult buffer(VkDevice device)
    { VkBufferCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
      create.size = 4096u;
      create.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
      VkBuffer made = VK_NULL_HANDLE;
      return backend_.on_vkCreateBuffer(device, &create, nullptr, &made); }

    VkImage image(VkDevice device)
    { VkImageCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
      create.imageType = VK_IMAGE_TYPE_2D;
      create.format = VK_FORMAT_R8G8B8A8_UNORM;
      create.extent = {16u, 16u, 1u};
      create.mipLevels = 1u;
      create.arrayLayers = 1u;
      create.samples = VK_SAMPLE_COUNT_1_BIT;
      create.tiling = VK_IMAGE_TILING_OPTIMAL;
      create.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
      VkImage made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(backend_.on_vkCreateImage(device, &create, nullptr, &made)), static_cast<int>(VK_SUCCESS));
      return made; }

    void serve(const av::HostGpu &gpu) { backend_.initialize(gpu, nullptr, imports_); }
    void logic_op(VkCommandBuffer recording) { backend_.on_vkCmdSetLogicOpEXT(recording, VK_LOGIC_OP_COPY); }
    void end_session() { backend_.shut_down(); }

    VulkanBackend    &backend() { return backend_; }
    av::RecordingLog &sink() { return sink_; }
    const av::HostGpu &gpu() const { return gpu_; }

private:
    void name_instance(std::uint32_t index)
    { const Physical &physical = driver.physicals[index];
      backend_.made(HandleKind::instance, physical.instance);
      backend_.made_through(physical.instance);
      backend_.made(HandleKind::physical_device, physical.handle);
      backend_.made_through(0u); }

    av::MockPlatform platform_;
    av::ImportTable  imports_;
    av::RecordingLog sink_;
    av::DriverLog    lines_;
    VulkanBackend    backend_;
    av::HostGpu      gpu_;
};

constexpr std::uint64_t first_structure = 0x9100u;
constexpr std::uint64_t second_structure = 0x9200u;

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physical, uint32_t *count,
                                                                    VkQueueFamilyProperties *properties)
{ touched(physical);
  if (properties == nullptr) {
      *count = 1u;
      return;
  }
  if (*count > 1u) *count = 1u;
  if (*count == 1u)
      properties[0] = VkQueueFamilyProperties{VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT, 1u,
                                              0u, {1u, 1u, 1u}}; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice physical, VkPhysicalDeviceFeatures *features)
{ touched(physical);
  *features = {};
  features->robustBufferAccess = VK_TRUE; }

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice physical, const char *,
                                                                    uint32_t *count, VkExtensionProperties *)
{ touched(physical);
  *count = 0u;
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice physical, VkPhysicalDeviceProperties *properties)
{ touched(physical);
  driver.described = as_number(physical);
  *properties = {}; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice named, VkPhysicalDeviceProperties2 *properties)
{ const Physical &physical = touched(named);
  properties->properties = {};
  for (auto *link = static_cast<VkBaseOutStructure *>(properties->pNext); link != nullptr; link = link->pNext) {
      if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR)
          reinterpret_cast<VkPhysicalDeviceAccelerationStructurePropertiesKHR *>(link)->maxGeometryCount =
              physical.geometries;
      if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR)
          reinterpret_cast<VkPhysicalDeviceRayTracingPipelinePropertiesKHR *>(link)->maxRayDispatchInvocationCount =
              physical.invocations;
  } }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physical,
                                                               VkPhysicalDeviceMemoryProperties *properties)
{ touched(physical);
  *properties = VkPhysicalDeviceMemoryProperties{};
  properties->memoryTypeCount = 1u;
  properties->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  properties->memoryTypes[0].heapIndex = 0u;
  properties->memoryHeapCount = 1u;
  properties->memoryHeaps[0].size = 8ull << 30;
  properties->memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physical,
                                                                VkPhysicalDeviceMemoryProperties2 *properties)
{ driver.diagnosed_on = as_number(physical);
  vkGetPhysicalDeviceMemoryProperties(physical, &properties->memoryProperties); }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceExternalBufferProperties(VkPhysicalDevice physical,
                                                                       const VkPhysicalDeviceExternalBufferInfo *,
                                                                       VkExternalBufferProperties *answer)
{ touched(physical);
  answer->externalMemoryProperties.externalMemoryFeatures = VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT; }

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice physical,
                                                                         const VkPhysicalDeviceImageFormatInfo2 *,
                                                                         VkImageFormatProperties2 *properties)
{ touched(physical);
  for (auto *link = static_cast<VkBaseOutStructure *>(properties->pNext); link != nullptr; link = link->pNext)
      if (link->sType == VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES)
          reinterpret_cast<VkExternalImageFormatProperties *>(link)->externalMemoryProperties.externalMemoryFeatures =
              VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *,
                                              const VkAllocationCallbacks *, VkDevice *out)
{ touched(physical);
  if (driver.made == most_devices) return VK_ERROR_OUT_OF_HOST_MEMORY;
  const std::uint64_t made = driver.reused != 0u ? driver.reused : 0x3000u + 0x100u * (driver.made + 1u);
  driver.reused = 0u;
  driver.devices[driver.made] = made;
  driver.made_on[driver.made] = as_number(physical);
  driver.made++;
  *out = as_handle<VkDevice>(made);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks *) {}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice device, uint32_t, uint32_t, VkQueue *queue)
{ *queue = as_handle<VkQueue>(as_number(device) + 0x40u); }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo *,
                                                   const VkAllocationCallbacks *, VkCommandPool *)
{ return VK_ERROR_OUT_OF_HOST_MEMORY; }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice) { return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t *version)
{ *version = VK_API_VERSION_1_3;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *create, const VkAllocationCallbacks *,
                                                VkInstance *out)
{ driver.loaded_alone = nullptr;
  for (auto *next = static_cast<const VkBaseInStructure *>(create->pNext); next != nullptr; next = next->pNext) {
      if (next->sType != VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_LIST_LUNARG) continue;
      const auto *const alone = reinterpret_cast<const VkDirectDriverLoadingListLUNARG *>(next);
      if (alone->mode == VK_DIRECT_DRIVER_LOADING_MODE_EXCLUSIVE_LUNARG && alone->driverCount == 1u)
          driver.loaded_alone = alone->pDrivers[0].pfnGetInstanceProcAddr;
  }
  driver.loading_asked = false;
  for (std::uint32_t at = 0u; at < create->enabledExtensionCount; at++)
      if (std::strcmp(create->ppEnabledExtensionNames[at], VK_LUNARG_DIRECT_DRIVER_LOADING_EXTENSION_NAME) == 0)
          driver.loading_asked = true;
  *out = as_handle<VkInstance>(driver.physicals[driver.creating].instance);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks *)
{ for (Physical &physical : driver.physicals)
      if (physical.instance == as_number(instance)) physical.gone = true; }

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo *, const VkAllocationCallbacks *,
                                                VkDeviceMemory *)
{ return VK_ERROR_OUT_OF_DEVICE_MEMORY; }

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice device, const VkBufferCreateInfo *create,
                                              const VkAllocationCallbacks *, VkBuffer *buffer)
{ driver.created_on = as_number(device);
  driver.created_with = external_types(create->pNext, VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO);
  driver.next_object += 0x100u;
  *buffer = as_handle<VkBuffer>(driver.next_object);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice, VkBuffer, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice device, const VkImageCreateInfo *create,
                                             const VkAllocationCallbacks *, VkImage *image)
{ driver.created_on = as_number(device);
  driver.created_with = external_types(create->pNext, VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO);
  driver.next_object += 0x100u;
  *image = as_handle<VkImage>(driver.next_object);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage, const VkAllocationCallbacks *) {}

VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice, VkImage, VkMemoryRequirements *needs)
{ *needs = {4096u, 4096u, 1u}; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name)
{ const Physical *const physical = instance_named(as_number(instance));
  if (physical != nullptr && physical->gone) driver.asked_of_gone++;
  if (device_entry_named(name)) driver.device_entries_asked_of_instances++;
  if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&vkGetPhysicalDeviceMemoryProperties);
  if (std::strcmp(name, "vkGetPhysicalDeviceMultisamplePropertiesEXT") != 0) return nullptr;
  driver.resolved_through = as_number(instance);
  return physical != nullptr && physical->extended ? reinterpret_cast<PFN_vkVoidFunction>(&fake_sample_grid) : nullptr; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *name)
{ const Physical *const physical = made_on(device);
  if (physical == nullptr) return nullptr;
  if (physical->imports && std::strcmp(name, "vkGetMemoryFdPropertiesKHR") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_fd_properties);
  if (physical->losable && std::strcmp(name, "vkAvLoseDeviceAV") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_lose);
  if (std::strcmp(name, "vkCmdBuildAccelerationStructuresKHR") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_build);
  if (std::strcmp(name, "vkGetAccelerationStructureBuildSizesKHR") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_build_sizes);
  if (!physical->extended) return nullptr;
  if (std::strcmp(name, "vkGetDeferredOperationResultKHR") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_operation_result);
  if (std::strcmp(name, "vkCmdSetLogicOpEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fake_logic_op);
  return nullptr; }

}

TEST(vulkan_backend_devices, a_refused_allocation_is_diagnosed_on_its_own_device_s_physical_device_after_another_instance_ended)
{ Rig rig;
  const VkDevice first = rig.device_on(0u);
  const VkDevice second = rig.device_on(1u);
  rig.destroy_device(second);
  rig.destroy_instance(1u);
  CHECK(driver.physicals[1].gone);
  CHECK_EQ(static_cast<int>(rig.allocate(first)), static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY));
  CHECK(rig.sink().holding("the same allocation without the guest's chain"));
  CHECK_EQ(driver.diagnosed_on, driver.physicals[0].handle);
  CHECK_EQ(driver.asked_of_gone, 0u); }

TEST(vulkan_backend_devices, a_timed_queue_reads_its_own_device_s_physical_device_after_another_instance_ended)
{ setenv("AV_VK_SUBMIT_TIMING", "1", 1);
  Rig rig;
  unsetenv("AV_VK_SUBMIT_TIMING");
  const VkDevice first = rig.device_on(0u);
  const VkDevice second = rig.device_on(1u);
  rig.destroy_device(second);
  rig.destroy_instance(1u);
  VkQueue queue = VK_NULL_HANDLE;
  rig.backend().on_vkGetDeviceQueue(first, 0u, 0u, &queue);
  CHECK(queue != VK_NULL_HANDLE);
  CHECK_EQ(driver.described, driver.physicals[0].handle);
  CHECK_EQ(driver.asked_of_gone, 0u); }

TEST(vulkan_backend_devices, a_build_is_held_to_its_own_device_s_limits_after_another_instance_ended)
{ Rig rig;
  const VkDevice first = rig.device_on(0u);
  const VkDevice second = rig.device_on(1u);
  const VkCommandBuffer recording = rig.recorder(first, first_structure);
  rig.destroy_device(second);
  rig.destroy_instance(1u);
  rig.build(recording, first_structure, 9u);
  CHECK_EQ(driver.builds, 0u);
  CHECK(rig.sink().holding("names more geometries than the device allows"));
  CHECK(rig.backend().lost());
  CHECK_EQ(driver.asked_of_gone, 0u); }

TEST(vulkan_backend_devices, a_build_within_its_device_s_limits_reaches_the_driver_whatever_another_device_allows)
{ Rig rig;
  const VkDevice first = rig.device_on(0u);
  const VkDevice second = rig.device_on(1u);
  const VkCommandBuffer narrow = rig.recorder(first, first_structure);
  const VkCommandBuffer wide = rig.recorder(second, second_structure);
  rig.build(narrow, first_structure, 8u);
  CHECK_EQ(driver.builds, 1u);
  rig.build(wide, second_structure, 16u);
  CHECK_EQ(driver.builds, 2u);
  CHECK(!rig.backend().lost());
  rig.build(narrow, first_structure, 9u);
  CHECK_EQ(driver.builds, 2u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_backend_devices, a_slot_bound_to_another_gpu_holds_its_builds_to_the_new_gpu_s_limits)
{ Rig rig;
  av::HostGpu first_gpu;
  av::HostGpu second_gpu;
  rig.serve(first_gpu);
  const VkDevice wide = rig.device_on(1u);
  rig.build(rig.recorder(wide, first_structure), first_structure, 9u);
  CHECK_EQ(driver.builds, 1u);
  rig.end_session();
  rig.serve(second_gpu);
  const VkDevice narrow = rig.device_on(3u);
  const VkCommandBuffer recording = rig.recorder(narrow, second_structure);
  rig.build(recording, second_structure, 9u);
  CHECK_EQ(driver.builds, 1u);
  CHECK(rig.sink().holding("names more geometries than the device allows"));
  CHECK(rig.backend().lost());
  rig.end_session();
  rig.serve(second_gpu);
  const VkDevice again = rig.device_on(3u);
  rig.build(rig.recorder(again, first_structure), first_structure, 8u);
  CHECK_EQ(driver.builds, 2u); }

TEST(vulkan_backend_devices, a_build_on_a_device_the_backend_never_made_is_refused)
{ Rig rig;
  constexpr std::uint64_t invented = 0x6000u;
  rig.backend().made_through(driver.physicals[0].handle);
  rig.backend().made(HandleKind::device, invented);
  rig.backend().made_through(0u);
  rig.build(rig.recorder(as_handle<VkDevice>(invented), first_structure), first_structure, 1u);
  CHECK_EQ(driver.builds, 0u);
  CHECK(rig.sink().holding("names a device the backend never made"));
  CHECK(rig.backend().lost()); }

TEST(vulkan_backend_devices, a_buffer_or_image_takes_its_external_types_from_the_device_it_names)
{ Rig rig;
  const VkDevice importing = rig.device_on(0u);
  const VkDevice plain = rig.device_on(1u);
  CHECK_EQ(static_cast<int>(rig.buffer(importing)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.created_on, as_number(importing));
  CHECK_EQ(driver.created_with, static_cast<std::uint64_t>(VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT));
  CHECK_EQ(static_cast<int>(rig.buffer(plain)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.created_on, as_number(plain));
  CHECK_EQ(driver.created_with, 0u);
  const VkImage shared = rig.image(importing);
  CHECK_EQ(driver.created_with, static_cast<std::uint64_t>(VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT));
  CHECK(rig.backend().knows_handle(as_number(shared), av::VulkanObjectKind::external_image));
  const VkImage own = rig.image(plain);
  CHECK_EQ(driver.created_on, as_number(plain));
  CHECK_EQ(driver.created_with, 0u);
  CHECK(!rig.backend().knows_handle(as_number(own), av::VulkanObjectKind::external_image));
  CHECK_EQ(driver.asked_of_gone, 0u); }

TEST(vulkan_backend_devices, losing_the_session_loses_every_device_it_made)
{ Rig rig;
  const VkDevice first = rig.device_on(0u);
  const VkDevice second = rig.device_on(1u);
  CHECK(rig.backend().lose_device());
  CHECK_EQ(driver.losses, 2u);
  CHECK(lost(as_number(first)));
  CHECK(lost(as_number(second))); }

// The device that cannot be lost sits between two that can, so whichever way the backend walks its devices, one of
// them comes after it.
TEST(vulkan_backend_devices, a_device_that_cannot_be_lost_keeps_no_other_device_from_being_lost)
{ Rig rig;
  const VkDevice before = rig.device_on(0u);
  const VkDevice stubborn = rig.device_on(2u);
  const VkDevice after = rig.device_on(1u);
  CHECK(!rig.backend().lose_device());
  CHECK_EQ(driver.losses, 2u);
  CHECK(lost(as_number(before)));
  CHECK(lost(as_number(after)));
  CHECK(!lost(as_number(stubborn)));
  rig.destroy_device(stubborn);
  driver.losses = 0u;
  CHECK(rig.backend().lose_device());
  CHECK_EQ(driver.losses, 2u); }

TEST(vulkan_backend_devices, a_session_with_no_device_has_none_to_lose)
{ Rig rig;
  CHECK(!rig.backend().lose_device());
  CHECK_EQ(driver.losses, 0u); }


// The instance named last is the one that ends, so an entry point taken from "the instance made last" is the freed one.
TEST(vulkan_backend_devices, an_instance_s_extension_command_resolves_through_it_after_the_instance_made_after_it_ended)
{ Rig rig;
  rig.create_instance(0u);
  rig.create_instance(2u);
  rig.destroy_instance(2u);
  rig.sample_grid(0u);
  CHECK_EQ(driver.answers, 1u);
  CHECK_EQ(driver.answered_on, driver.physicals[0].handle);
  CHECK_EQ(driver.resolved_through, driver.physicals[0].instance);
  CHECK_EQ(driver.asked_of_gone, 0u); }

TEST(vulkan_backend_devices, an_instance_s_extension_command_resolves_through_it_after_the_instance_made_before_it_ended)
{ Rig rig;
  rig.create_instance(2u);
  rig.create_instance(0u);
  rig.destroy_instance(2u);
  rig.sample_grid(0u);
  CHECK_EQ(driver.answers, 1u);
  CHECK_EQ(driver.answered_on, driver.physicals[0].handle);
  CHECK_EQ(driver.resolved_through, driver.physicals[0].instance);
  CHECK_EQ(driver.asked_of_gone, 0u); }

// Asked without the extension first, with it next and without it again: neither a missing entry point nor a found one
// carries over to the other instance.
TEST(vulkan_backend_devices, each_instance_answers_an_extension_command_by_its_own_extensions)
{ Rig rig;
  rig.create_instance(1u);
  rig.create_instance(0u);
  rig.sample_grid(1u);
  CHECK_EQ(driver.answers, 0u);
  CHECK_EQ(driver.resolved_through, driver.physicals[1].instance);
  CHECK(rig.backend().lost());
  CHECK_EQ(rig.sink().holding("no entry point of the object it names: vkGetPhysicalDeviceMultisamplePropertiesEXT"), 1u);
  rig.sample_grid(0u);
  CHECK_EQ(driver.answers, 1u);
  CHECK_EQ(driver.answered_on, driver.physicals[0].handle);
  CHECK_EQ(driver.resolved_through, driver.physicals[0].instance);
  rig.sample_grid(1u);
  CHECK_EQ(driver.answers, 1u);
  CHECK_EQ(driver.resolved_through, driver.physicals[1].instance); }

TEST(vulkan_backend_devices, an_ended_instance_leaves_no_entry_point_behind_for_its_handle)
{ Rig rig;
  rig.create_instance(0u);
  rig.sample_grid(0u);
  CHECK_EQ(driver.answers, 1u);
  rig.destroy_instance(0u);
  CHECK(!rig.backend().lost());
  rig.sample_grid(0u);
  CHECK_EQ(driver.answers, 1u);
  CHECK_EQ(driver.asked_of_gone, 0u);
  CHECK(rig.backend().lost());
  driver.physicals[0].extended = false;
  rig.create_instance(0u);
  rig.sample_grid(0u);
  CHECK_EQ(driver.answers, 1u);
  CHECK_EQ(driver.resolved_through, driver.physicals[0].instance); }

TEST(vulkan_backend_devices, a_device_extension_command_resolves_through_its_own_device_and_never_an_instance)
{ Rig rig;
  const VkDevice plain = rig.device_on(1u);
  const VkDevice extended = rig.device_on(0u);
  CHECK_EQ(static_cast<int>(rig.operation_result(extended)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.answers, 1u);
  CHECK_EQ(driver.answered_on, as_number(extended));
  CHECK(!rig.backend().lost());
  CHECK_EQ(static_cast<int>(rig.operation_result(plain)), static_cast<int>(VK_ERROR_DEVICE_LOST));
  CHECK_EQ(driver.answers, 1u);
  CHECK(rig.backend().lost());
  CHECK_EQ(rig.sink().holding("no entry point of the object it names: vkGetDeferredOperationResultKHR"), 1u);
  CHECK_EQ(driver.answers, 1u);
  CHECK_EQ(driver.device_entries_asked_of_instances, 0u); }

TEST(vulkan_backend_devices, a_command_buffer_s_extension_command_resolves_through_the_device_it_was_made_on)
{ Rig rig;
  const VkDevice plain = rig.device_on(1u);
  const VkDevice extended = rig.device_on(0u);
  const VkCommandBuffer refused = rig.recorder(plain, first_structure);
  const VkCommandBuffer answered = rig.recorder(extended, second_structure);
  rig.logic_op(answered);
  CHECK_EQ(driver.answers, 1u);
  CHECK_EQ(driver.answered_on, as_number(answered));
  CHECK(!rig.backend().lost());
  rig.logic_op(refused);
  CHECK_EQ(driver.answers, 1u);
  CHECK(rig.backend().lost());
  CHECK_EQ(rig.sink().holding("no entry point of the object it names: vkCmdSetLogicOpEXT"), 1u);
  CHECK_EQ(driver.device_entries_asked_of_instances, 0u); }

// The driver hands the ended device's handle to a device without the extension: it answers for itself.
TEST(vulkan_backend_devices, an_ended_device_leaves_no_entry_point_behind_for_its_handle)
{ Rig rig;
  const VkDevice ended = rig.device_on(0u);
  CHECK_EQ(static_cast<int>(rig.operation_result(ended)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.answers, 1u);
  rig.destroy_device(ended);
  CHECK_EQ(static_cast<int>(rig.operation_result(ended)), static_cast<int>(VK_ERROR_DEVICE_LOST));
  driver.reused = as_number(ended);
  const VkDevice successor = rig.device_on(1u);
  CHECK_EQ(as_number(successor), as_number(ended));
  CHECK_EQ(static_cast<int>(rig.operation_result(successor)), static_cast<int>(VK_ERROR_DEVICE_LOST));
  CHECK_EQ(driver.answers, 1u); }

TEST(vulkan_backend_devices, an_instance_loads_the_driver_of_its_own_gpu_and_no_other_until_the_session_ends)
{ Rig rig;
  rig.create_instance(0u);
  CHECK(driver.loaded_alone == nullptr);
  CHECK(!driver.loading_asked);
  rig.backend().load_only(&vkGetInstanceProcAddr);
  rig.create_instance(1u);
  CHECK(driver.loaded_alone == &vkGetInstanceProcAddr);
  CHECK(driver.loading_asked);
  rig.backend().shut_down();
  driver.physicals[0].instance = 0x140u;
  rig.create_instance(0u);
  CHECK(driver.loaded_alone == nullptr);
  CHECK(!driver.loading_asked); }

// The session ends every object a guest left alive; this driver made none of them real.
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice, VkCommandPool, const VkAllocationCallbacks *) {}
