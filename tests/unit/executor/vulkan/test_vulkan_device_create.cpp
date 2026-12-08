#include "core/log/driver_log.hpp"
#include "executor/host_lifecycle_gate.hpp"
#include "executor/vulkan/vulkan_backend.hpp"
#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_backend_probe.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <cstdint>
#include <cstring>

using HandleKind = av::vkproto::HandleKind;

namespace {

constexpr std::uint64_t instance = 0x100u;
constexpr std::uint64_t physical = 0x200u;
constexpr std::uint64_t first_device = 0x3000u;
constexpr std::uint64_t unserved_device = 0x3900u;
constexpr std::uint32_t device_slots = 4u;

const char *const guest_extensions[] = {"VK_KHR_swapchain", "VK_KHR_push_descriptor"};
const char *const one_of_them[] = {"VK_KHR_swapchain"};
const char *const both_and_more[] = {"VK_KHR_external_memory", "VK_KHR_push_descriptor", "VK_KHR_swapchain"};

// The driver's vkCreateDevice: it refuses the first creates it is told to as naming an extension it lacks, and notes
// whether the create it accepts enables every extension the guest named.
struct Creates {
    std::uint32_t calls = 0u;
    std::uint32_t refused = 0u;
    bool          accepted_every = false;
    bool          memory_answered = true;
};

Creates creates;

bool enables(const VkDeviceCreateInfo &create, const char *name)
{ for (std::uint32_t at = 0u; at < create.enabledExtensionCount; at++)
      if (std::strcmp(create.ppEnabledExtensionNames[at], name) == 0) return true;
  return false; }

VkDeviceCreateInfo naming(const char *const *names, std::uint32_t count)
{ VkDeviceCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  create.enabledExtensionCount = count;
  create.ppEnabledExtensionNames = names;
  return create; }

template <typename H>
H as_handle(std::uint64_t raw)
{ H handle = VK_NULL_HANDLE;
  std::memcpy(&handle, &raw, sizeof handle);
  return handle; }

class Rig {
public:
    Rig() : gate_(), sink_(), lines_(sink_, "vulkan: "), backend_(lines_)
    { av::fake_vulkan = av::FakeVulkanDriver{};
      av::fake_vulkan.families = 1u;
      av::fake_vulkan.family_flags[0] = VK_QUEUE_GRAPHICS_BIT;
      creates = Creates{};
      gate_.driven_by(VK_DRIVER_ID_NVIDIA_PROPRIETARY);
      backend_.gate_lifecycle(&gate_);
      backend_.made(HandleKind::instance, instance);
      backend_.made_through(instance);
      backend_.made(HandleKind::physical_device, physical);
      backend_.made_through(0u); }
    ~Rig() { backend_.shut_down(); }

    VkResult create(VkDevice &made)
    { const float             priority = 1.0f;
      VkDeviceQueueCreateInfo queue = {};
      queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
      queue.queueCount = 1u;
      queue.pQueuePriorities = &priority;
      VkDeviceCreateInfo create = naming(guest_extensions, 2u);
      create.queueCreateInfoCount = 1u;
      create.pQueueCreateInfos = &queue;
      made = VK_NULL_HANDLE;
      return backend_.on_vkCreateDevice(as_handle<VkPhysicalDevice>(physical), &create, nullptr, &made); }

    // The physical device's families are known, as vkCreateDevice learns them before it makes the device.
    VkResult serve_made(const char *const *names, std::uint32_t count)
    { const VkDeviceCreateInfo      guest = naming(guest_extensions, 2u);
      const VkQueueFamilyProperties family = {VK_QUEUE_GRAPHICS_BIT, 1u, 0u, {1u, 1u, 1u}};
      av::VulkanBackendProbe        probe(backend_);
      if (probe.open_device(physical, unserved_device, &family, 1u) != av::Status::ok) return VK_ERROR_UNKNOWN;
      if (!gate_.devices().take(device_slots)) return VK_ERROR_TOO_MANY_OBJECTS;
      return probe.serve_made(as_handle<VkPhysicalDevice>(physical), guest,
                                                         naming(names, count), as_handle<VkDevice>(unserved_device),
                                                         device_slots); }

    std::uint32_t held() { return gate_.devices().held(); }
    std::uint32_t served() { return av::VulkanBackendProbe(backend_).devices_served(); }
    std::uint32_t holding(const char *text) const { return sink_.holding(text); }

private:
    av::HostLifecycleGate gate_;
    av::RecordingLog      sink_;
    av::DriverLog         lines_;
    av::VulkanBackend     backend_;
};

}

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo *create,
                                              const VkAllocationCallbacks *, VkDevice *out)
{ creates.calls++;
  if (creates.calls <= creates.refused) return VK_ERROR_EXTENSION_NOT_PRESENT;
  creates.accepted_every = enables(*create, guest_extensions[0]) && enables(*create, guest_extensions[1]);
  *out = as_handle<VkDevice>(first_device + 0x10u * creates.calls);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{ properties->properties = {}; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *properties)
{ *properties = VkPhysicalDeviceMemoryProperties{}; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{ if (creates.memory_answered && std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&vkGetPhysicalDeviceMemoryProperties);
  return nullptr; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *) { return nullptr; }

}

TEST(vulkan_device_create, a_device_whose_entry_points_cannot_be_loaded_is_refused_and_its_host_device_and_room_go_back)
{ Rig rig;
  creates.memory_answered = false;
  VkDevice made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.create(made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK(made == VK_NULL_HANDLE);
  CHECK_EQ(creates.calls, 1u);
  CHECK_EQ(av::fake_vulkan.device_destroys, 1u);
  CHECK(av::fake_vulkan.destroyed_device[0] == as_handle<VkDevice>(first_device + 0x10u));
  CHECK_EQ(rig.held(), 0u);
  CHECK_EQ(rig.served(), 0u);
  CHECK_EQ(rig.holding("answered no vkGetPhysicalDeviceMemoryProperties"), 1u); }

TEST(vulkan_device_create, a_device_refused_for_its_entry_points_leaves_nothing_the_next_device_trips_on)
{ Rig rig;
  creates.memory_answered = false;
  VkDevice made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.create(made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  creates.memory_answered = true;
  CHECK_EQ(static_cast<int>(rig.create(made)), static_cast<int>(VK_SUCCESS));
  CHECK(made == as_handle<VkDevice>(first_device + 0x20u));
  CHECK_EQ(rig.served(), 1u);
  CHECK(rig.held() != 0u);
  CHECK_EQ(av::fake_vulkan.device_destroys, 1u); }

TEST(vulkan_device_create, every_extension_the_guest_enables_is_enabled_on_the_host_device_whichever_create_the_driver_takes)
{ for (std::uint32_t refused = 0u; refused < 3u; refused++) {
      Rig rig;
      creates.refused = refused;
      VkDevice made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(rig.create(made)), static_cast<int>(VK_SUCCESS));
      CHECK_EQ(creates.calls, refused + 1u);
      CHECK(creates.accepted_every);
      CHECK_EQ(rig.served(), 1u);
  } }

TEST(vulkan_device_create, a_host_device_made_without_an_extension_the_guest_enabled_is_destroyed_and_refused)
{ Rig rig;
  CHECK_EQ(static_cast<int>(rig.serve_made(one_of_them, 1u)), static_cast<int>(VK_ERROR_EXTENSION_NOT_PRESENT));
  CHECK_EQ(av::fake_vulkan.device_destroys, 1u);
  CHECK(av::fake_vulkan.destroyed_device[0] == as_handle<VkDevice>(unserved_device));
  CHECK_EQ(rig.held(), 0u);
  CHECK_EQ(rig.served(), 0u);
  CHECK_EQ(rig.holding("made without an extension the guest enabled"), 1u); }

TEST(vulkan_device_create, a_host_device_made_with_every_extension_the_guest_enabled_and_more_is_served)
{ Rig rig;
  CHECK_EQ(static_cast<int>(rig.serve_made(both_and_more, 3u)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(av::fake_vulkan.device_destroys, 0u);
  CHECK_EQ(rig.held(), device_slots);
  CHECK_EQ(rig.served(), 1u); }
