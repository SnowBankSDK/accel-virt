#include "core/log/driver_log.hpp"
#include "executor/host_lifecycle_gate.hpp"
#include "executor/vulkan/vulkan_backend.hpp"
#include "harness/executor/vulkan_backend_probe.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>
#include <thread>

using av::VulkanBackend;
using av::VulkanBackendProbe;
using HandleKind = av::vkproto::HandleKind;

namespace {

constexpr std::uint32_t most_fences = 64u;
constexpr std::uint32_t most_calls = 64u;

struct Call {
    const char   *what;
    std::uint64_t handle;
};

struct FakeDriver {
    bool          fence_signalled[most_fences] = {};
    std::uint32_t fences = 0u;
    Call          calls[most_calls] = {};
    std::uint32_t call_count = 0u;
    VkDeviceSize  needed = 1024u;
    VkResult      create_result = VK_SUCCESS;
    std::uint64_t next = 0x9000u;
    VkDeviceAddress buffer_address = 0u;
    std::uint64_t traced_address = 0u;
    std::uint32_t traces = 0u;
    std::uint32_t joins = 0u;
    std::uint32_t updates = 0u;
    std::uint32_t sparse_binds = 0u;
    VkDeviceSize  alignment = 256u;
};

FakeDriver driver;

template <typename H>
H as_handle(std::uint64_t raw)
{ H handle = VK_NULL_HANDLE;
  std::memcpy(&handle, &raw, sizeof handle);
  return handle; }

template <typename H>
std::uint64_t as_wire(H handle)
{ std::uint64_t raw = 0u;
  std::memcpy(&raw, &handle, sizeof handle);
  return raw; }

void called(const char *what, std::uint64_t handle)
{ if (driver.call_count < most_calls) driver.calls[driver.call_count] = Call{what, handle};
  driver.call_count++; }

std::uint32_t calls_of(const char *what, std::uint64_t handle)
{ std::uint32_t seen = 0u;
  for (std::uint32_t at = 0u; at < driver.call_count && at < most_calls; at++)
      if (std::strcmp(driver.calls[at].what, what) == 0 && driver.calls[at].handle == handle) seen++;
  return seen; }

template <typename H>
VkResult invent(H *out, const char *what)
{ if (driver.create_result != VK_SUCCESS) return driver.create_result;
  driver.next += 0x10u;
  *out = as_handle<H>(driver.next);
  called(what, driver.next);
  return VK_SUCCESS; }

constexpr std::uint64_t instance = 0x100u;
constexpr std::uint64_t physical = 0x200u;
constexpr std::uint64_t device = 0x300u;
constexpr std::uint64_t queue = 0x400u;
constexpr std::uint64_t command_pool = 0x500u;
constexpr std::uint64_t cb = 0x600u;
constexpr std::uint64_t other_cb = 0x601u;
constexpr std::uint64_t descriptor_pool = 0x700u;
constexpr std::uint64_t set = 0x800u;
constexpr std::uint64_t gib = 1ull << 30;

class Rig {
public:
    Rig() : sink_(), lines_(sink_, "vulkan: "), backend_(lines_), probe_(backend_)
    { driver = FakeDriver{};
      backend_.made(HandleKind::instance, instance);
      backend_.made_through(instance);
      backend_.made(HandleKind::physical_device, physical);
      backend_.made_through(0u);
      const float             priority = 1.0f;
      VkDeviceQueueCreateInfo queues = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0u, 0u, 1u, &priority};
      VkDeviceCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
      create.queueCreateInfoCount = 1u;
      create.pQueueCreateInfos = &queues;
      VkDevice made_device = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(backend_.on_vkCreateDevice(as_handle<VkPhysicalDevice>(physical), &create, nullptr,
                                                           &made_device)),
               static_cast<int>(VK_SUCCESS));
      backend_.made(HandleKind::device, as_wire(made_device));
      backend_.made_through(device);
      backend_.made(HandleKind::queue, queue);
      backend_.made(HandleKind::command_pool, command_pool);
      backend_.made(HandleKind::descriptor_pool, descriptor_pool);
      backend_.made_through(command_pool);
      backend_.made(HandleKind::command_buffer, cb);
      backend_.made(HandleKind::command_buffer, other_cb);
      backend_.made_through(descriptor_pool);
      backend_.made(HandleKind::descriptor_set, set);
      backend_.made_through(0u);
      CHECK(probe_.queue_on(queue, device, 0u) == av::Status::ok);
      CHECK(probe_.pool_on(command_pool, device, 0u) == av::Status::ok); }
    ~Rig() { backend_.shut_down(); }

    VulkanBackend      &backend() { return backend_; }
    VulkanBackendProbe &probe() { return probe_; }
    av::RecordingLog   &sink() { return sink_; }
    VkDevice            host_device() const { return as_handle<VkDevice>(device); }

    void known(HandleKind kind, std::uint64_t handle)
    { backend_.made_through(device);
      backend_.made(kind, handle);
      backend_.made_through(0u); }

    void record(std::uint64_t buffer, HandleKind kind, std::uint64_t named)
    { probe_.begin_frame(true);
      std::uint64_t handle = 0u;
      CHECK(backend_.handle_for(HandleKind::command_buffer, buffer, handle));
      CHECK(backend_.handle_for(kind, named, handle));
      probe_.begin_frame(false); }

    void submit(std::uint64_t buffer)
    { const VkCommandBuffer buffers[1] = {as_handle<VkCommandBuffer>(buffer)};
      VkSubmitInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
      info.commandBufferCount = 1u;
      info.pCommandBuffers = buffers;
      CHECK_EQ(static_cast<int>(backend_.on_vkQueueSubmit(as_handle<VkQueue>(queue), 1u, &info, VK_NULL_HANDLE)),
               static_cast<int>(VK_SUCCESS)); }

    void gpu_finishes()
    { for (std::uint32_t index = 0u; index < driver.fences; index++) driver.fence_signalled[index] = true;
      backend_.end_batch();
      probe_.guard().reap(); }

    VkDeviceMemory allocate(VkDeviceSize bytes)
    { VkPhysicalDeviceMemoryProperties types = {};
      backend_.on_vkGetPhysicalDeviceMemoryProperties(as_handle<VkPhysicalDevice>(physical), &types);
      VkMemoryAllocateInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
      info.allocationSize = bytes;
      info.memoryTypeIndex = 0u;
      CHECK(types.memoryTypeCount != 0u);
      VkDeviceMemory made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(backend_.on_vkAllocateMemory(host_device(), &info, nullptr, &made)),
               static_cast<int>(VK_SUCCESS));
      return made; }

private:
    av::RecordingLog   sink_;
    av::DriverLog      lines_;
    VulkanBackend      backend_;
    VulkanBackendProbe probe_;
};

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

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice, const VkFenceCreateInfo *, const VkAllocationCallbacks *, VkFence *fence)
{ if (driver.fences == most_fences) return VK_ERROR_OUT_OF_HOST_MEMORY;
  driver.fence_signalled[driver.fences] = false;
  *fence = reinterpret_cast<VkFence>(static_cast<std::uintptr_t>(driver.fences++) + 1u);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice, VkFence, const VkAllocationCallbacks *)
{}

VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice, uint32_t count, const VkFence *fences)
{ for (uint32_t at = 0u; at < count; at++)
      driver.fence_signalled[reinterpret_cast<std::uintptr_t>(fences[at]) - 1u] = false;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence fence)
{ return driver.fence_signalled[reinterpret_cast<std::uintptr_t>(fence) - 1u] ? VK_SUCCESS : VK_NOT_READY; }

VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice, uint32_t, const VkFence *fences, VkBool32, uint64_t)
{ return driver.fence_signalled[reinterpret_cast<std::uintptr_t>(fences[0]) - 1u] ? VK_SUCCESS : VK_TIMEOUT; }

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue, uint32_t, const VkSubmitInfo *, VkFence)
{ return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice)
{ return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance, const VkAllocationCallbacks *)
{}

VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks *)
{}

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

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *properties)
{ *properties = VkPhysicalDeviceMemoryProperties{};
  properties->memoryHeapCount = 1u;
  properties->memoryHeaps[0].size = 8 * gib;
  properties->memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
  properties->memoryTypeCount = 1u;
  properties->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  properties->memoryTypes[0].heapIndex = 0u; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physical_device,
                                                                VkPhysicalDeviceMemoryProperties2 *properties)
{ vkGetPhysicalDeviceMemoryProperties(physical_device, &properties->memoryProperties); }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceExternalBufferProperties(VkPhysicalDevice, const VkPhysicalDeviceExternalBufferInfo *,
                                                                       VkExternalBufferProperties *properties)
{ properties->externalMemoryProperties = VkExternalMemoryProperties{}; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties *properties)
{ *properties = VkPhysicalDeviceProperties{}; }

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo *, const VkAllocationCallbacks *,
                                                VkDeviceMemory *memory)
{ return invent(memory, "vkAllocateMemory"); }

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks *)
{ called("vkFreeMemory", as_wire(memory)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage image, const VkAllocationCallbacks *)
{ called("vkDestroyImage", as_wire(image)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView view, const VkAllocationCallbacks *)
{ called("vkDestroyImageView", as_wire(view)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyBufferView(VkDevice, VkBufferView view, const VkAllocationCallbacks *)
{ called("vkDestroyBufferView", as_wire(view)); }

VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice, VkSampler sampler, const VkAllocationCallbacks *)
{ called("vkDestroySampler", as_wire(sampler)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyPipeline(VkDevice, VkPipeline pipeline, const VkAllocationCallbacks *)
{ called("vkDestroyPipeline", as_wire(pipeline)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineLayout(VkDevice, VkPipelineLayout layout, const VkAllocationCallbacks *)
{ called("vkDestroyPipelineLayout", as_wire(layout)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyRenderPass(VkDevice, VkRenderPass pass, const VkAllocationCallbacks *)
{ called("vkDestroyRenderPass", as_wire(pass)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyFramebuffer(VkDevice, VkFramebuffer framebuffer, const VkAllocationCallbacks *)
{ called("vkDestroyFramebuffer", as_wire(framebuffer)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(VkDevice, VkQueryPool queries, const VkAllocationCallbacks *)
{ called("vkDestroyQueryPool", as_wire(queries)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyEvent(VkDevice, VkEvent event, const VkAllocationCallbacks *)
{ called("vkDestroyEvent", as_wire(event)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout layout, const VkAllocationCallbacks *)
{ called("vkDestroyDescriptorSetLayout", as_wire(layout)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool pool, const VkAllocationCallbacks *)
{ called("vkDestroyDescriptorPool", as_wire(pool)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice, VkCommandPool pool, const VkAllocationCallbacks *)
{ called("vkDestroyCommandPool", as_wire(pool)); }

VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice, VkBuffer buffer, const VkAllocationCallbacks *)
{ called("vkDestroyBuffer", as_wire(buffer)); }

VKAPI_ATTR void VKAPI_CALL vkFreeCommandBuffers(VkDevice, VkCommandPool, uint32_t count, const VkCommandBuffer *buffers)
{ for (uint32_t at = 0u; at < count; at++) called("vkFreeCommandBuffers", as_wire(buffers[at])); }

VKAPI_ATTR VkResult VKAPI_CALL vkFreeDescriptorSets(VkDevice, VkDescriptorPool, uint32_t count, const VkDescriptorSet *sets)
{ for (uint32_t at = 0u; at < count; at++) called("vkFreeDescriptorSets", as_wire(sets[at]));
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyShaderEXT(VkDevice, VkShaderEXT shader, const VkAllocationCallbacks *)
{ called("vkDestroyShaderEXT", as_wire(shader)); }

VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(VkDevice, VkBuffer, VkMemoryRequirements *needs)
{ *needs = VkMemoryRequirements{driver.needed, driver.alignment, 1u}; }

VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice, VkImage, VkMemoryRequirements *needs)
{ *needs = VkMemoryRequirements{driver.needed, driver.alignment, 1u}; }

VKAPI_ATTR void VKAPI_CALL vkGetImageSparseMemoryRequirements(VkDevice, VkImage, uint32_t *count,
                                                              VkSparseImageMemoryRequirements *needs)
{ if (needs != nullptr && *count != 0u) {
      needs[0] = VkSparseImageMemoryRequirements{};
      needs[0].formatProperties.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      needs[0].formatProperties.imageGranularity = {128u, 128u, 1u};
      needs[0].imageMipTailFirstLod = 1u;
  }
  *count = 1u; }

VKAPI_ATTR VkResult VKAPI_CALL vkQueueBindSparse(VkQueue, uint32_t, const VkBindSparseInfo *, VkFence)
{ driver.sparse_binds++;
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo *, const VkAllocationCallbacks *,
                                             VkImage *image)
{ return invent(image, "vkCreateImage"); }

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice,
                                                                         const VkPhysicalDeviceImageFormatInfo2 *,
                                                                         VkImageFormatProperties2 *)
{ return VK_ERROR_FORMAT_NOT_SUPPORTED; }

VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice, VkBuffer buffer, VkDeviceMemory, VkDeviceSize)
{ called("vkBindBufferMemory", as_wire(buffer));
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice, VkImage image, VkDeviceMemory, VkDeviceSize)
{ called("vkBindImageMemory", as_wire(image));
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory2(VkDevice, uint32_t count, const VkBindBufferMemoryInfo *binds)
{ for (uint32_t at = 0u; at < count; at++) called("vkBindBufferMemory2", as_wire(binds[at].buffer));
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory2(VkDevice, uint32_t count, const VkBindImageMemoryInfo *binds)
{ for (uint32_t at = 0u; at < count; at++) called("vkBindImageMemory2", as_wire(binds[at].image));
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice, const VkImageViewCreateInfo *, const VkAllocationCallbacks *,
                                                 VkImageView *view)
{ return invent(view, "vkCreateImageView"); }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBufferView(VkDevice, const VkBufferViewCreateInfo *, const VkAllocationCallbacks *,
                                                  VkBufferView *view)
{ return invent(view, "vkCreateBufferView"); }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(VkDevice, const VkFramebufferCreateInfo *, const VkAllocationCallbacks *,
                                                   VkFramebuffer *framebuffer)
{ return invent(framebuffer, "vkCreateFramebuffer"); }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass(VkDevice, const VkRenderPassCreateInfo *, const VkAllocationCallbacks *,
                                                  VkRenderPass *pass)
{ return invent(pass, "vkCreateRenderPass"); }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{ properties->properties = {}; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice, const VkBufferCreateInfo *, const VkAllocationCallbacks *,
                                              VkBuffer *buffer)
{ return invent(buffer, "vkCreateBuffer"); }

VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, uint32_t, const VkWriteDescriptorSet *, uint32_t,
                                                  const VkCopyDescriptorSet *)
{ driver.updates++; }

VKAPI_ATTR VkDeviceAddress VKAPI_CALL vkGetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo *)
{ return driver.buffer_address; }

VKAPI_ATTR void VKAPI_CALL vkCmdTraceRaysIndirect2KHR(VkCommandBuffer, VkDeviceAddress address)
{ driver.traces++;
  driver.traced_address = address; }

VKAPI_ATTR VkResult VKAPI_CALL vkDeferredOperationJoinKHR(VkDevice, VkDeferredOperationKHR)
{ driver.joins++;
  return VK_THREAD_DONE_KHR; }

static VKAPI_ATTR VkResult VKAPI_CALL fake_ray_tracing(VkDevice, VkDeferredOperationKHR, VkPipelineCache, uint32_t count,
                                                       const VkRayTracingPipelineCreateInfoKHR *,
                                                       const VkAllocationCallbacks *, VkPipeline *pipelines)
{ for (uint32_t at = 0u; at < count; at++) pipelines[at] = as_handle<VkPipeline>(0x9A0u + at);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) {}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{ if (std::strcmp(name, "vkCreateRayTracingPipelinesKHR") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&fake_ray_tracing);
  if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&vkGetPhysicalDeviceMemoryProperties);
  if (std::strcmp(name, "vkDestroyShaderEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&vkDestroyShaderEXT);
  if (std::strcmp(name, "vkCmdTraceRaysIndirect2KHR") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&vkCmdTraceRaysIndirect2KHR);
  if (std::strcmp(name, "vkDeferredOperationJoinKHR") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&vkDeferredOperationJoinKHR);
  return nullptr; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{ if (std::strcmp(name, "vkFreeMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&vkFreeMemory);
  return nullptr; }

}

namespace {

struct DestroyCase {
    HandleKind    kind;
    std::uint64_t handle;
    const char   *what;
    void        (*destroy)(VulkanBackend &backend, VkDevice on, std::uint64_t handle);
};

const DestroyCase destroy_cases[] = {
    {HandleKind::image, 0xA01u, "vkDestroyImage",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroyImage(d, as_handle<VkImage>(h), nullptr); }},
    {HandleKind::image_view, 0xA02u, "vkDestroyImageView",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroyImageView(d, as_handle<VkImageView>(h), nullptr); }},
    {HandleKind::buffer_view, 0xA03u, "vkDestroyBufferView",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroyBufferView(d, as_handle<VkBufferView>(h), nullptr); }},
    {HandleKind::sampler, 0xA04u, "vkDestroySampler",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroySampler(d, as_handle<VkSampler>(h), nullptr); }},
    {HandleKind::pipeline, 0xA05u, "vkDestroyPipeline",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroyPipeline(d, as_handle<VkPipeline>(h), nullptr); }},
    {HandleKind::pipeline_layout, 0xA06u, "vkDestroyPipelineLayout",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) {
         b.on_vkDestroyPipelineLayout(d, as_handle<VkPipelineLayout>(h), nullptr);
     }},
    {HandleKind::render_pass, 0xA07u, "vkDestroyRenderPass",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroyRenderPass(d, as_handle<VkRenderPass>(h), nullptr); }},
    {HandleKind::framebuffer, 0xA08u, "vkDestroyFramebuffer",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroyFramebuffer(d, as_handle<VkFramebuffer>(h), nullptr); }},
    {HandleKind::query_pool, 0xA09u, "vkDestroyQueryPool",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroyQueryPool(d, as_handle<VkQueryPool>(h), nullptr); }},
    {HandleKind::event, 0xA0Au, "vkDestroyEvent",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroyEvent(d, as_handle<VkEvent>(h), nullptr); }},
    {HandleKind::shader_ext, 0xA0Bu, "vkDestroyShaderEXT",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) { b.on_vkDestroyShaderEXT(d, as_handle<VkShaderEXT>(h), nullptr); }},
    {HandleKind::descriptor_set_layout, 0xA0Cu, "vkDestroyDescriptorSetLayout",
     [](VulkanBackend &b, VkDevice d, std::uint64_t h) {
         b.on_vkDestroyDescriptorSetLayout(d, as_handle<VkDescriptorSetLayout>(h), nullptr);
     }},
};

void free_recorder(Rig &rig)
{ const VkCommandBuffer buffers[1] = {as_handle<VkCommandBuffer>(cb)};
  rig.backend().on_vkFreeCommandBuffers(rig.host_device(), as_handle<VkCommandPool>(command_pool), 1u, buffers); }

}

TEST(vulkan_backend_objects, each_destroy_of_an_object_a_submitted_command_buffer_names_waits_for_the_gpu_and_the_buffer_then_destroys_it_once)
{ for (const DestroyCase &named : destroy_cases) {
      if (named.kind == HandleKind::descriptor_set_layout) continue;
      Rig rig;
      rig.known(named.kind, named.handle);
      rig.record(cb, named.kind, named.handle);
      rig.submit(cb);
      named.destroy(rig.backend(), rig.host_device(), named.handle);
      CHECK_EQ(calls_of(named.what, named.handle), 0u);
      rig.gpu_finishes();
      CHECK_EQ(calls_of(named.what, named.handle), 0u);
      free_recorder(rig);
      CHECK_EQ(calls_of(named.what, named.handle), 1u);
      CHECK_EQ(driver.call_count, 2u);
  } }

TEST(vulkan_backend_objects, each_destroy_while_unrelated_work_is_in_flight_waits_only_for_the_gpu)
{ for (const DestroyCase &named : destroy_cases) {
      Rig rig;
      rig.known(named.kind, named.handle);
      rig.record(cb, HandleKind::descriptor_set, set);
      rig.submit(cb);
      named.destroy(rig.backend(), rig.host_device(), named.handle);
      CHECK_EQ(calls_of(named.what, named.handle), 0u);
      rig.gpu_finishes();
      CHECK_EQ(calls_of(named.what, named.handle), 1u);
      CHECK_EQ(driver.call_count, 1u);
  } }

TEST(vulkan_backend_objects, each_destroy_on_an_idle_gpu_destroys_that_object_at_once)
{ for (const DestroyCase &named : destroy_cases) {
      Rig rig;
      rig.known(named.kind, named.handle);
      named.destroy(rig.backend(), rig.host_device(), named.handle);
      CHECK_EQ(calls_of(named.what, named.handle), 1u);
      CHECK_EQ(driver.call_count, 1u);
  } }

TEST(vulkan_backend_objects, a_command_buffer_freed_after_its_submission_is_freed_only_once_the_gpu_is_past_it)
{ Rig rig;
  rig.record(cb, HandleKind::descriptor_set, set);
  rig.submit(cb);
  const VkCommandBuffer buffers[2] = {as_handle<VkCommandBuffer>(cb), as_handle<VkCommandBuffer>(other_cb)};
  rig.backend().on_vkFreeCommandBuffers(rig.host_device(), as_handle<VkCommandPool>(command_pool), 2u, buffers);
  CHECK_EQ(calls_of("vkFreeCommandBuffers", cb), 0u);
  CHECK_EQ(calls_of("vkFreeCommandBuffers", other_cb), 0u);
  rig.gpu_finishes();
  CHECK_EQ(calls_of("vkFreeCommandBuffers", cb), 1u);
  CHECK_EQ(calls_of("vkFreeCommandBuffers", other_cb), 1u); }

TEST(vulkan_backend_objects, a_descriptor_set_freed_while_a_submission_names_it_is_freed_after_the_gpu_and_the_free_answers_success)
{ Rig rig;
  rig.record(cb, HandleKind::descriptor_set, set);
  rig.submit(cb);
  const VkDescriptorSet sets[1] = {as_handle<VkDescriptorSet>(set)};
  CHECK_EQ(static_cast<int>(rig.backend().on_vkFreeDescriptorSets(rig.host_device(),
                                                                  as_handle<VkDescriptorPool>(descriptor_pool), 1u, sets)),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(calls_of("vkFreeDescriptorSets", set), 0u);
  rig.gpu_finishes();
  CHECK_EQ(calls_of("vkFreeDescriptorSets", set), 0u);
  free_recorder(rig);
  CHECK_EQ(calls_of("vkFreeDescriptorSets", set), 1u); }

TEST(vulkan_backend_objects, a_buffer_bound_inside_its_memory_keeps_the_memory_and_one_past_its_end_never_reaches_the_driver)
{ Rig rig;
  const VkDeviceMemory memory = rig.allocate(4096u);
  const VkBuffer       buffer = as_handle<VkBuffer>(0xB01u);
  driver.needed = 1024u;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindBufferMemory(rig.host_device(), buffer, memory, 3072u)),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(calls_of("vkBindBufferMemory", 0xB01u), 1u);
  CHECK(rig.probe().guard().holding(0xB01u, as_wire(memory)));
  const VkBuffer other = as_handle<VkBuffer>(0xB02u);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindBufferMemory(rig.host_device(), other, memory, 3073u)),
           static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY));
  CHECK_EQ(calls_of("vkBindBufferMemory", 0xB02u), 0u);
  CHECK_EQ(rig.sink().holding("does not fit its memory"), 1u);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindBufferMemory(rig.host_device(), other,
                                                                as_handle<VkDeviceMemory>(0xDEAD0u), 0u)),
           static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY)); }

TEST(vulkan_backend_objects, binding_buffers_in_a_batch_is_refused_whole_when_one_does_not_fit_and_keeps_each_memory_when_all_do)
{ Rig rig;
  const VkDeviceMemory memory = rig.allocate(4096u);
  driver.needed = 2048u;
  VkBindBufferMemoryInfo binds[2] = {};
  binds[0] = {VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, nullptr, as_handle<VkBuffer>(0xB01u), memory, 0u};
  binds[1] = {VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, nullptr, as_handle<VkBuffer>(0xB02u), memory, 4096u};
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindBufferMemory2(rig.host_device(), 2u, binds)),
           static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY));
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindBufferMemory2KHR(rig.host_device(), 2u, binds)),
           static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY));
  CHECK_EQ(driver.call_count, 1u);
  binds[1].memoryOffset = 2048u;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindBufferMemory2(rig.host_device(), 2u, binds)),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(calls_of("vkBindBufferMemory2", 0xB01u), 1u);
  CHECK_EQ(calls_of("vkBindBufferMemory2", 0xB02u), 1u);
  CHECK(rig.probe().guard().holding(0xB01u, as_wire(memory)));
  CHECK(rig.probe().guard().holding(0xB02u, as_wire(memory)));
  binds[0].buffer = as_handle<VkBuffer>(0xB03u);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindBufferMemory2KHR(rig.host_device(), 1u, binds)),
           static_cast<int>(VK_SUCCESS));
  CHECK(rig.probe().guard().holding(0xB03u, as_wire(memory))); }

TEST(vulkan_backend_objects, an_image_bound_inside_its_memory_keeps_the_memory_and_one_that_overruns_it_is_refused)
{ Rig rig;
  const VkDeviceMemory memory = rig.allocate(4096u);
  driver.needed = 4096u;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindImageMemory(rig.host_device(), as_handle<VkImage>(0xC01u), memory, 0u)),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(calls_of("vkBindImageMemory", 0xC01u), 1u);
  CHECK(rig.probe().guard().holding(0xC01u, as_wire(memory)));
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindImageMemory(rig.host_device(), as_handle<VkImage>(0xC02u), memory, 256u)),
           static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY));
  CHECK_EQ(calls_of("vkBindImageMemory", 0xC02u), 0u); }

TEST(vulkan_backend_objects, binding_images_in_a_batch_is_refused_whole_when_one_does_not_fit_and_keeps_each_memory_when_all_do)
{ Rig rig;
  const VkDeviceMemory memory = rig.allocate(4096u);
  driver.needed = 2048u;
  VkBindImageMemoryInfo binds[2] = {};
  binds[0] = {VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, nullptr, as_handle<VkImage>(0xC01u), memory, 0u};
  binds[1] = {VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, nullptr, as_handle<VkImage>(0xC02u), memory, 3072u};
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindImageMemory2(rig.host_device(), 2u, binds)),
           static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY));
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindImageMemory2KHR(rig.host_device(), 2u, binds)),
           static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY));
  CHECK_EQ(driver.call_count, 1u);
  binds[1].memoryOffset = 2048u;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindImageMemory2KHR(rig.host_device(), 2u, binds)),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(calls_of("vkBindImageMemory2", 0xC01u), 1u);
  CHECK_EQ(calls_of("vkBindImageMemory2", 0xC02u), 1u);
  CHECK(rig.probe().guard().holding(0xC01u, as_wire(memory)));
  CHECK(rig.probe().guard().holding(0xC02u, as_wire(memory)));
  binds[0].image = as_handle<VkImage>(0xC03u);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkBindImageMemory2(rig.host_device(), 1u, binds)),
           static_cast<int>(VK_SUCCESS));
  CHECK(rig.probe().guard().holding(0xC03u, as_wire(memory))); }

TEST(vulkan_backend_objects, a_view_keeps_what_it_was_made_from_and_a_failed_create_keeps_nothing)
{ Rig rig;
  VkImageCreateInfo image = {};
  image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = VK_FORMAT_R8G8B8A8_UNORM;
  image.extent = {4u, 4u, 1u};
  image.mipLevels = 1u;
  image.arrayLayers = 1u;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  VkImage viewed = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateImage(rig.host_device(), &image, nullptr, &viewed)),
           static_cast<int>(VK_SUCCESS));
  VkBufferCreateInfo buffer = {};
  buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  buffer.size = 256u;
  VkBuffer texels = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateBuffer(rig.host_device(), &buffer, nullptr, &texels)),
           static_cast<int>(VK_SUCCESS));
  VkImageViewCreateInfo image_view = {};
  image_view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  image_view.image = viewed;
  image_view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  image_view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
  VkImageView made_image_view = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateImageView(rig.host_device(), &image_view, nullptr, &made_image_view)),
           static_cast<int>(VK_SUCCESS));
  CHECK(rig.probe().guard().holding(as_wire(made_image_view), as_wire(viewed)));
  VkBufferViewCreateInfo buffer_view = {};
  buffer_view.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO;
  buffer_view.buffer = texels;
  buffer_view.range = VK_WHOLE_SIZE;
  VkBufferView made_buffer_view = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateBufferView(rig.host_device(), &buffer_view, nullptr, &made_buffer_view)),
           static_cast<int>(VK_SUCCESS));
  CHECK(rig.probe().guard().holding(as_wire(made_buffer_view), as_wire(texels)));
  driver.create_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
  VkImageView refused = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateImageView(rig.host_device(), &image_view, nullptr, &refused)),
           static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY));
  VkBufferView refused_buffer = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateBufferView(rig.host_device(), &buffer_view, nullptr, &refused_buffer)),
           static_cast<int>(VK_ERROR_OUT_OF_DEVICE_MEMORY)); }

TEST(vulkan_backend_objects, a_framebuffer_keeps_each_attachment_and_an_imageless_one_keeps_none)
{ Rig rig;
  const VkAttachmentDescription described[2] = {};
  const VkSubpassDescription subpass = {};
  VkRenderPassCreateInfo pass = {};
  pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  pass.attachmentCount = 2u;
  pass.pAttachments = described;
  pass.subpassCount = 1u;
  pass.pSubpasses = &subpass;
  VkRenderPass made_pass = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateRenderPass(rig.host_device(), &pass, nullptr, &made_pass)),
           static_cast<int>(VK_SUCCESS));
  const VkImageView attachments[2] = {as_handle<VkImageView>(0xD01u), as_handle<VkImageView>(0xD02u)};
  VkFramebufferCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  create.renderPass = made_pass;
  create.attachmentCount = 2u;
  create.pAttachments = attachments;
  VkFramebuffer made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateFramebuffer(rig.host_device(), &create, nullptr, &made)),
           static_cast<int>(VK_SUCCESS));
  CHECK(rig.probe().guard().holding(as_wire(made), 0xD01u));
  CHECK(rig.probe().guard().holding(as_wire(made), 0xD02u));
  VkFramebufferAttachmentImageInfo images[2] = {};
  VkFramebufferAttachmentsCreateInfo imaged = {};
  imaged.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO;
  imaged.attachmentImageInfoCount = 2u;
  imaged.pAttachmentImageInfos = images;
  create.flags = VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT;
  create.pNext = &imaged;
  VkFramebuffer imageless = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateFramebuffer(rig.host_device(), &create, nullptr, &imageless)),
           static_cast<int>(VK_SUCCESS));
  CHECK(!rig.probe().guard().holding(as_wire(imageless), 0xD01u));
  CHECK(!rig.probe().guard().tracked(as_wire(imageless))); }

TEST(vulkan_backend_objects, a_descriptor_update_reaches_the_driver_and_the_set_keeps_what_it_now_names)
{ Rig rig;
  const VkDescriptorSetLayoutBinding bindings[1] = {{2u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2u, VK_SHADER_STAGE_ALL, nullptr}};
  VkDescriptorSetLayoutCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  create.bindingCount = 1u;
  create.pBindings = bindings;
  CHECK_STATUS(rig.probe().add_layout(0xE00u, device, create), av::Status::ok);
  CHECK_STATUS(rig.probe().add_set(set, 0xE00u), av::Status::ok);
  VkDescriptorImageInfo image = {};
  image.imageView = as_handle<VkImageView>(0xD01u);
  VkWriteDescriptorSet write = {};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = as_handle<VkDescriptorSet>(set);
  write.dstBinding = 2u;
  write.dstArrayElement = 1u;
  write.descriptorCount = 1u;
  write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  write.pImageInfo = &image;
  rig.backend().on_vkUpdateDescriptorSets(rig.host_device(), 1u, &write, 0u, nullptr);
  CHECK_EQ(driver.updates, 1u);
  CHECK(rig.probe().guard().described(set, 2u, 1u, 0xD01u));
  CHECK(!rig.probe().guard().described(set, 2u, 0u, 0xD01u)); }

namespace {

// A trace reaches the driver only with a ray tracing pipeline bound.
void bind_tracing(Rig &rig)
{ VkRayTracingPipelineCreateInfoKHR create = {};
  create.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
  VkPipeline pipeline = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateRayTracingPipelinesKHR(rig.host_device(), VK_NULL_HANDLE,
                                                                            VK_NULL_HANDLE, 1u, &create, nullptr, &pipeline)),
           static_cast<int>(VK_SUCCESS));
  rig.backend().on_vkCmdBindPipeline(as_handle<VkCommandBuffer>(cb), VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline); }

}

TEST(vulkan_backend_objects, an_indirect_trace_reads_its_arguments_only_from_inside_a_buffer_whose_address_was_asked_for)
{ Rig rig;
  bind_tracing(rig);
  VkBufferCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  create.size = 4096u;
  create.usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  VkBuffer buffer = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateBuffer(rig.host_device(), &create, nullptr, &buffer)),
           static_cast<int>(VK_SUCCESS));
  const VkCommandBuffer recording = as_handle<VkCommandBuffer>(cb);
  constexpr VkDeviceAddress base = 0x100000u;
  rig.backend().on_vkCmdTraceRaysIndirect2KHR(recording, base);
  CHECK_EQ(driver.traces, 0u);
  CHECK_EQ(rig.sink().holding("an indirect trace names an address outside every buffer"), 1u);
  driver.buffer_address = base;
  VkBufferDeviceAddressInfo asked = {};
  asked.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
  asked.buffer = buffer;
  CHECK_EQ(rig.backend().on_vkGetBufferDeviceAddress(rig.host_device(), &asked), base);
  rig.backend().on_vkCmdTraceRaysIndirect2KHR(recording, base + 64u);
  CHECK_EQ(driver.traces, 1u);
  CHECK_EQ(driver.traced_address, base + 64u);
  rig.backend().on_vkCmdTraceRaysIndirect2KHR(recording, base + 4096u - 8u);
  CHECK_EQ(driver.traces, 1u); }

TEST(vulkan_backend_objects, the_extension_spelling_of_the_address_query_admits_the_buffer_too)
{ Rig rig;
  bind_tracing(rig);
  VkBufferCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  create.size = 4096u;
  create.usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  VkBuffer buffer = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateBuffer(rig.host_device(), &create, nullptr, &buffer)),
           static_cast<int>(VK_SUCCESS));
  driver.buffer_address = 0x200000u;
  VkBufferDeviceAddressInfo asked = {};
  asked.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
  asked.buffer = buffer;
  CHECK_EQ(rig.backend().on_vkGetBufferDeviceAddressKHR(rig.host_device(), &asked), VkDeviceAddress{0x200000u});
  rig.backend().on_vkCmdTraceRaysIndirect2KHR(as_handle<VkCommandBuffer>(cb), 0x200000u);
  CHECK_EQ(driver.traces, 1u); }

TEST(vulkan_backend_objects, two_buffers_bound_at_one_address_both_admit_it_and_the_second_keeps_it_after_the_first_ends)
{ Rig rig;
  bind_tracing(rig);
  VkBufferCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  create.size = 4096u;
  create.usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  VkBuffer buffers[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
  for (VkBuffer &buffer : buffers)
      CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateBuffer(rig.host_device(), &create, nullptr, &buffer)),
               static_cast<int>(VK_SUCCESS));
  driver.buffer_address = 0x300000u;
  VkBufferDeviceAddressInfo asked = {};
  asked.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
  for (const VkBuffer buffer : buffers) {
      asked.buffer = buffer;
      CHECK_EQ(rig.backend().on_vkGetBufferDeviceAddress(rig.host_device(), &asked), VkDeviceAddress{0x300000u});
  }
  CHECK_EQ(rig.sink().holding("could not be recorded"), 0u);
  rig.backend().ended(as_wire(buffers[0]));
  rig.backend().on_vkCmdTraceRaysIndirect2KHR(as_handle<VkCommandBuffer>(cb), 0x300000u);
  CHECK_EQ(driver.traces, 1u);
  rig.backend().ended(as_wire(buffers[1]));
  rig.backend().on_vkCmdTraceRaysIndirect2KHR(as_handle<VkCommandBuffer>(cb), 0x300000u);
  CHECK_EQ(driver.traces, 1u); }

TEST(vulkan_backend_objects, an_address_asked_for_a_buffer_made_without_address_use_is_logged_as_unrecorded)
{ Rig rig;
  bind_tracing(rig);
  VkBufferCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  create.size = 4096u;
  create.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  VkBuffer buffer = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateBuffer(rig.host_device(), &create, nullptr, &buffer)),
           static_cast<int>(VK_SUCCESS));
  driver.buffer_address = 0x400000u;
  VkBufferDeviceAddressInfo asked = {};
  asked.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
  asked.buffer = buffer;
  CHECK_EQ(rig.backend().on_vkGetBufferDeviceAddress(rig.host_device(), &asked), VkDeviceAddress{0x400000u});
  CHECK_EQ(rig.sink().holding("could not be recorded"), 1u);
  rig.backend().on_vkCmdTraceRaysIndirect2KHR(as_handle<VkCommandBuffer>(cb), 0x400000u);
  CHECK_EQ(driver.traces, 0u); }

namespace {

VkBuffer sparse_buffer(Rig &rig, VkBufferCreateFlags flags)
{ VkBufferCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  create.flags = flags;
  create.size = 4096u;
  create.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  VkBuffer made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateBuffer(rig.host_device(), &create, nullptr, &made)),
           static_cast<int>(VK_SUCCESS));
  return made; }

VkImage sparse_image(Rig &rig)
{ VkImageCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  create.flags = VK_IMAGE_CREATE_SPARSE_BINDING_BIT | VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT;
  create.imageType = VK_IMAGE_TYPE_2D;
  create.format = VK_FORMAT_R8G8B8A8_UNORM;
  create.extent = {512u, 512u, 1u};
  create.mipLevels = 2u;
  create.arrayLayers = 1u;
  create.samples = VK_SAMPLE_COUNT_1_BIT;
  VkImage made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateImage(rig.host_device(), &create, nullptr, &made)),
           static_cast<int>(VK_SUCCESS));
  return made; }

VkResult bind_buffer(Rig &rig, VkBuffer buffer, const VkSparseMemoryBind &bind)
{ const VkSparseBufferMemoryBindInfo range = {buffer, 1u, &bind};
  VkBindSparseInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_BIND_SPARSE_INFO;
  info.bufferBindCount = 1u;
  info.pBufferBinds = &range;
  return rig.backend().on_vkQueueBindSparse(as_handle<VkQueue>(queue), 1u, &info, VK_NULL_HANDLE); }

VkResult bind_image(Rig &rig, VkImage image, const VkSparseImageMemoryBind *blocks, const VkSparseMemoryBind *opaque)
{ const VkSparseImageMemoryBindInfo        resident = {image, 1u, blocks};
  const VkSparseImageOpaqueMemoryBindInfo whole = {image, 1u, opaque};
  VkBindSparseInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_BIND_SPARSE_INFO;
  info.imageBindCount = blocks != nullptr ? 1u : 0u;
  info.pImageBinds = &resident;
  info.imageOpaqueBindCount = opaque != nullptr ? 1u : 0u;
  info.pImageOpaqueBinds = &whole;
  return rig.backend().on_vkQueueBindSparse(as_handle<VkQueue>(queue), 1u, &info, VK_NULL_HANDLE); }

}

TEST(vulkan_backend_objects, a_sparse_buffer_bind_inside_its_buffer_and_memory_keeps_the_memory)
{ Rig rig;
  const VkDeviceMemory memory = rig.allocate(4096u);
  const VkBuffer       buffer = sparse_buffer(rig, VK_BUFFER_CREATE_SPARSE_BINDING_BIT);
  driver.needed = 4096u;
  CHECK_EQ(static_cast<int>(bind_buffer(rig, buffer, VkSparseMemoryBind{1024u, 3072u, memory, 1024u, 0u})),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.sparse_binds, 1u);
  CHECK(rig.probe().guard().holding(as_wire(buffer), as_wire(memory)));
  CHECK(!rig.backend().lost()); }

TEST(vulkan_backend_objects, a_sparse_buffer_bind_outside_its_buffer_or_memory_or_into_a_buffer_not_made_sparse_never_reaches_the_driver)
{ const VkSparseMemoryBind refused[] = {
      {1024u, 3072u, VK_NULL_HANDLE, 2048u, 0u},
      {8192u - 256u, 512u, VK_NULL_HANDLE, 0u, 0u},
      {128u, 256u, VK_NULL_HANDLE, 0u, 0u},
      {0u, 256u, VK_NULL_HANDLE, 128u, 0u},
  };
  for (const VkSparseMemoryBind &shape : refused) {
      Rig rig;
      const VkDeviceMemory memory = rig.allocate(4096u);
      const VkBuffer       buffer = sparse_buffer(rig, VK_BUFFER_CREATE_SPARSE_BINDING_BIT);
      driver.needed = 4096u + 4096u;
      VkSparseMemoryBind bind = shape;
      bind.memory = memory;
      CHECK_EQ(static_cast<int>(bind_buffer(rig, buffer, bind)), static_cast<int>(VK_ERROR_DEVICE_LOST));
      CHECK_EQ(driver.sparse_binds, 0u);
      CHECK(!rig.probe().guard().holding(as_wire(buffer), as_wire(memory)));
      CHECK(rig.backend().lost());
  }
  Rig rig;
  const VkDeviceMemory memory = rig.allocate(4096u);
  const VkBuffer       plain = sparse_buffer(rig, 0u);
  CHECK_EQ(static_cast<int>(bind_buffer(rig, plain, VkSparseMemoryBind{0u, 256u, memory, 0u, 0u})),
           static_cast<int>(VK_ERROR_DEVICE_LOST));
  CHECK_EQ(driver.sparse_binds, 0u);
  CHECK_EQ(rig.sink().holding("not made for sparse binding"), 1u); }

TEST(vulkan_backend_objects, sparse_image_blocks_and_opaque_ranges_bind_only_inside_the_image_and_its_memory)
{ Rig rig;
  const VkDeviceMemory memory = rig.allocate(4096u);
  const VkImage        image = sparse_image(rig);
  driver.needed = 8192u;
  VkSparseImageMemoryBind blocks = {};
  blocks.subresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u};
  blocks.extent = {128u, 128u, 1u};
  blocks.memory = memory;
  blocks.memoryOffset = 3840u;
  CHECK_EQ(static_cast<int>(bind_image(rig, image, &blocks, nullptr)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.sparse_binds, 1u);
  CHECK(rig.probe().guard().holding(as_wire(image), as_wire(memory)));
  const VkSparseMemoryBind tail = {4096u, 256u, memory, 0u, 0u};
  CHECK_EQ(static_cast<int>(bind_image(rig, image, nullptr, &tail)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.sparse_binds, 2u);
  blocks.extent = {256u, 128u, 1u};
  CHECK_EQ(static_cast<int>(bind_image(rig, image, &blocks, nullptr)), static_cast<int>(VK_ERROR_DEVICE_LOST));
  blocks.extent = {128u, 128u, 1u};
  blocks.subresource.mipLevel = 1u;
  blocks.memoryOffset = 0u;
  CHECK_EQ(static_cast<int>(bind_image(rig, image, &blocks, nullptr)), static_cast<int>(VK_ERROR_DEVICE_LOST));
  const VkSparseMemoryBind past = {8192u - 256u, 512u, memory, 0u, 0u};
  CHECK_EQ(static_cast<int>(bind_image(rig, image, nullptr, &past)), static_cast<int>(VK_ERROR_DEVICE_LOST));
  const VkSparseMemoryBind metadata = {0u, 256u, memory, 0u, VK_SPARSE_MEMORY_BIND_METADATA_BIT};
  CHECK_EQ(static_cast<int>(bind_image(rig, image, nullptr, &metadata)), static_cast<int>(VK_ERROR_DEVICE_LOST));
  CHECK_EQ(driver.sparse_binds, 2u); }

TEST(vulkan_backend_objects, joining_a_deferred_operation_shares_the_gpu_lifecycle_gate_and_is_refused_while_another_holds_it)
{ Rig rig;
  const VkDeferredOperationKHR operation = as_handle<VkDeferredOperationKHR>(0xE01u);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkDeferredOperationJoinKHR(rig.host_device(), operation)),
           static_cast<int>(VK_THREAD_DONE_KHR));
  CHECK_EQ(driver.joins, 1u);
  av::HostLifecycleGate gate(1000000u);
  gate.driven_by(VK_DRIVER_ID_NVIDIA_PROPRIETARY);
  rig.backend().gate_lifecycle(&gate);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkDeferredOperationJoinKHR(rig.host_device(), operation)),
           static_cast<int>(VK_THREAD_DONE_KHR));
  CHECK_EQ(gate.shares(), 1u);
  CHECK(gate.enter());
  VkResult    refused = VK_SUCCESS;
  std::thread joiner([&] { refused = rig.backend().on_vkDeferredOperationJoinKHR(rig.host_device(), operation); });
  joiner.join();
  gate.leave();
  CHECK_EQ(static_cast<int>(refused), static_cast<int>(VK_ERROR_OUT_OF_HOST_MEMORY));
  CHECK_EQ(driver.joins, 2u);
  CHECK_EQ(gate.refusals(), 1u);
  rig.backend().gate_lifecycle(nullptr); }
