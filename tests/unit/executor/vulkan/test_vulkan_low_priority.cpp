#include "core/log/driver_log.hpp"
#include "executor/vulkan/low_priority_queues.hpp"
#include "executor/vulkan/vulkan_backend.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>

namespace {

struct DeviceDriver {
    const char   *offered[4] = {};
    std::uint32_t offered_count = 0u;
    std::uint32_t creates = 0u;
    VkResult      results[4] = {VK_SUCCESS, VK_SUCCESS, VK_SUCCESS, VK_SUCCESS};
    bool          chained[4] = {};
    std::uint32_t priorities[4] = {};
    std::uint32_t links[4] = {};
    VkQueueGlobalPriorityKHR priority[4] = {};
    bool          prioritised_extension[4] = {};
    std::uint32_t extensions_seen[4] = {};
};

DeviceDriver driver;

class Rig {
public:
    // The physical device the devices are made on, named with its instance as the generated server names them.
    Rig() : sink_(), lines_(sink_, "vulkan: "), backend_(lines_)
    { driver = DeviceDriver{};
      backend_.made(av::vkproto::HandleKind::instance, 0x100u);
      backend_.made_through(0x100u);
      backend_.made(av::vkproto::HandleKind::physical_device, 0x200u);
      backend_.made_through(0u); }
    ~Rig() { backend_.shut_down(); }

    VkResult create(const VkDeviceCreateInfo &info)
    { VkDevice made = VK_NULL_HANDLE;
      return backend_.on_vkCreateDevice(reinterpret_cast<VkPhysicalDevice>(std::uintptr_t{0x200}), &info, nullptr, &made); }

private:
    av::RecordingLog  sink_;
    av::DriverLog     lines_;
    av::VulkanBackend backend_;
};

// Each queue info names a family of its own with one queue, as a device the host would create.
VkDeviceCreateInfo device_with(VkDeviceQueueCreateInfo *queues, std::uint32_t count)
{ for (std::uint32_t at = 0u; queues != nullptr && at < count; at++) {
      queues[at].queueFamilyIndex = at;
      queues[at].queueCount = 1u;
  }
  VkDeviceCreateInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  info.queueCreateInfoCount = count;
  info.pQueueCreateInfos = queues;
  return info; }

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t *count,
                                                                    VkQueueFamilyProperties *properties)
{ constexpr uint32_t offered = 32u;
  if (properties == nullptr) {
      *count = offered;
      return;
  }
  if (*count > offered) *count = offered;
  for (uint32_t family = 0u; family < *count; family++)
      properties[family] = VkQueueFamilyProperties{VK_QUEUE_GRAPHICS_BIT, 1u, 0u, {1u, 1u, 1u}}; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures *features)
{
    *features = {};
    features->robustBufferAccess = VK_TRUE;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{ properties->properties = {}; }

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char *, uint32_t *count,
                                                                    VkExtensionProperties *properties)
{
    if (properties == nullptr) {
        *count = driver.offered_count;
        return VK_SUCCESS;
    }
    for (std::uint32_t at = 0u; at < *count && at < driver.offered_count; at++) {
        properties[at] = {};
        std::strncpy(properties[at].extensionName, driver.offered[at], VK_MAX_EXTENSION_NAME_SIZE - 1u);
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo *info,
                                              const VkAllocationCallbacks *, VkDevice *device)
{
    const std::uint32_t call = driver.creates < 4u ? driver.creates : 3u;
    driver.creates++;
    driver.extensions_seen[call] = info->enabledExtensionCount;
    for (std::uint32_t at = 0u; at < info->enabledExtensionCount; at++)
        if (std::strcmp(info->ppEnabledExtensionNames[at], VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME) == 0)
            driver.prioritised_extension[call] = true;
    for (auto *link = static_cast<const VkBaseInStructure *>(info->pQueueCreateInfos[0].pNext); link != nullptr;
         link = link->pNext) {
        driver.links[call]++;
        if (link->sType != VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO) continue;
        driver.chained[call] = true;
        driver.priorities[call]++;
        driver.priority[call] = reinterpret_cast<const VkDeviceQueueGlobalPriorityCreateInfoKHR *>(link)->globalPriority;
    }
    *device = reinterpret_cast<VkDevice>(std::uintptr_t{0x300});
    return driver.results[call];
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *) { return nullptr; }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *p) { *p = {}; }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{
    if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(&vkGetPhysicalDeviceMemoryProperties);
    return nullptr;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks *) {}
VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance, const VkAllocationCallbacks *) {}

}

TEST(vulkan_low_priority, a_host_that_offers_global_priority_gets_every_queue_at_the_lowest_priority)
{ Rig rig;
  driver.offered[0] = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
  driver.offered_count = 1u;
  VkDeviceQueueCreateInfo queues[2] = {};
  queues[0].sType = queues[1].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  CHECK_EQ(static_cast<int>(rig.create(device_with(queues, 2u))), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.creates, 1u);
  CHECK(driver.chained[0]);
  CHECK_EQ(static_cast<int>(driver.priority[0]), static_cast<int>(VK_QUEUE_GLOBAL_PRIORITY_LOW));
  CHECK(driver.prioritised_extension[0]); }

TEST(vulkan_low_priority, a_host_without_it_gets_the_guest_s_device_unchanged)
{ Rig rig;
  VkDeviceQueueCreateInfo queue = {};
  queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  CHECK_EQ(static_cast<int>(rig.create(device_with(&queue, 1u))), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.creates, 1u);
  CHECK(!driver.chained[0]);
  CHECK(!driver.prioritised_extension[0]); }

TEST(vulkan_low_priority, a_refused_priority_falls_back_to_the_guest_s_device_so_it_is_never_lost)
{ Rig rig;
  driver.offered[0] = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
  driver.offered_count = 1u;
  driver.results[0] = VK_ERROR_NOT_PERMITTED_KHR;
  VkDeviceQueueCreateInfo queue = {};
  queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  CHECK_EQ(static_cast<int>(rig.create(device_with(&queue, 1u))), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.creates, 2u);
  CHECK(driver.chained[0]);
  CHECK(!driver.chained[1]);
  CHECK(!driver.prioritised_extension[1]); }

namespace {

struct GuestChain {
    explicit GuestChain(VkQueueGlobalPriorityKHR wanted)
    { first.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO;
      first.globalPriority = wanted;
      other.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
      other.pNext = reinterpret_cast<const VkBaseInStructure *>(&second);
      second.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO;
      second.globalPriority = wanted;
      first.pNext = &other;
      queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
      queue.pNext = &first; }

    VkDeviceQueueGlobalPriorityCreateInfoKHR first = {};
    VkBaseInStructure                        other = {};
    VkDeviceQueueGlobalPriorityCreateInfoKHR second = {};
    VkDeviceQueueCreateInfo                  queue = {};
};

}

TEST(vulkan_low_priority, a_priority_the_guest_chose_itself_is_lowered_where_it_is_and_never_chained_twice)
{ const VkQueueGlobalPriorityKHR asked[] = {VK_QUEUE_GLOBAL_PRIORITY_MEDIUM, VK_QUEUE_GLOBAL_PRIORITY_HIGH,
                                            VK_QUEUE_GLOBAL_PRIORITY_REALTIME};
  for (const VkQueueGlobalPriorityKHR wanted : asked) {
      Rig rig;
      driver.offered[0] = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
      driver.offered_count = 1u;
      GuestChain chain(wanted);
      CHECK_EQ(static_cast<int>(rig.create(device_with(&chain.queue, 1u))), static_cast<int>(VK_SUCCESS));
      CHECK_EQ(driver.creates, 1u);
      CHECK_EQ(driver.priorities[0], 2u);
      CHECK_EQ(driver.links[0], 3u);
      CHECK_EQ(static_cast<int>(chain.first.globalPriority), static_cast<int>(VK_QUEUE_GLOBAL_PRIORITY_LOW));
      CHECK_EQ(static_cast<int>(chain.second.globalPriority), static_cast<int>(VK_QUEUE_GLOBAL_PRIORITY_LOW));
      CHECK(driver.prioritised_extension[0]);
  } }

TEST(vulkan_low_priority, a_host_without_global_priority_takes_the_guest_s_own_priority_out_of_its_chain)
{ Rig rig;
  GuestChain chain(VK_QUEUE_GLOBAL_PRIORITY_REALTIME);
  CHECK_EQ(static_cast<int>(rig.create(device_with(&chain.queue, 1u))), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.creates, 1u);
  CHECK(!driver.chained[0]);
  CHECK_EQ(driver.links[0], 1u);
  CHECK(!driver.prioritised_extension[0]); }

TEST(vulkan_low_priority, a_refused_low_priority_falls_back_without_the_guest_s_priority_either)
{ Rig rig;
  driver.offered[0] = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
  driver.offered_count = 1u;
  driver.results[0] = VK_ERROR_NOT_PERMITTED_KHR;
  GuestChain chain(VK_QUEUE_GLOBAL_PRIORITY_HIGH);
  CHECK_EQ(static_cast<int>(rig.create(device_with(&chain.queue, 1u))), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(driver.creates, 2u);
  CHECK_EQ(static_cast<int>(driver.priority[0]), static_cast<int>(VK_QUEUE_GLOBAL_PRIORITY_LOW));
  CHECK(!driver.chained[1]);
  CHECK_EQ(driver.links[1], 1u); }

TEST(vulkan_low_priority, more_queue_families_than_the_table_holds_get_the_driver_s_default_priority_not_the_guest_s)
{ Rig rig;
  driver.offered[0] = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
  driver.offered_count = 1u;
  VkDeviceQueueCreateInfo queues[av::LowPriorityQueues::most_queue_infos + 1u] = {};
  for (auto &queue : queues) queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  GuestChain chain(VK_QUEUE_GLOBAL_PRIORITY_HIGH);
  queues[0].pNext = chain.queue.pNext;
  CHECK_EQ(static_cast<int>(rig.create(device_with(queues, av::LowPriorityQueues::most_queue_infos + 1u))),
           static_cast<int>(VK_SUCCESS));
  CHECK(!driver.chained[0]);
  CHECK_EQ(driver.links[0], 1u); }

TEST(vulkan_low_priority, stripping_a_device_with_no_queue_list_or_no_priority_changes_nothing)
{ av::LowPriorityQueues queues;
  VkDeviceCreateInfo none = device_with(nullptr, 2u);
  queues.strip(none);
  VkBaseInStructure other = {};
  other.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  VkDeviceQueueCreateInfo queue = {};
  queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  queue.pNext = &other;
  queues.strip(device_with(&queue, 1u));
  CHECK(queue.pNext == &other);
  CHECK(other.pNext == nullptr); }

TEST(vulkan_low_priority, the_ext_spelling_is_used_when_only_it_is_offered)
{ av::LowPriorityQueues queues;
  driver = DeviceDriver{};
  driver.offered[0] = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
  driver.offered_count = 1u;
  CHECK(queues.offered_by(reinterpret_cast<VkPhysicalDevice>(std::uintptr_t{0x200})));
  CHECK(std::strcmp(queues.extension(), VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME) == 0);
  CHECK(queues.invariants_hold()); }
