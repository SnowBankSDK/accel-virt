#include "executor/shim/physical_device_identity.hpp"
#include "executor/shim/vulkan_driver.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstdio>
#include <vulkan/vulkan.h>

TEST(vulkan_driver_find, every_gpu_of_the_host_is_listed_by_the_library_found_for_it_and_no_other_uuid_is)
{ constexpr std::uint32_t most_devices = 8u;
  VkApplicationInfo       application = {};
  application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  application.apiVersion = (1u << 22) | (1u << 12);
  VkInstanceCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  create.pApplicationInfo = &application;
  VkInstance       instance = VK_NULL_HANDLE;
  VkPhysicalDevice devices[most_devices] = {};
  std::uint32_t    count = most_devices;
  if (vkCreateInstance(&create, nullptr, &instance) != VK_SUCCESS ||
      vkEnumeratePhysicalDevices(instance, &count, devices) < 0 || count == 0u) {
      std::fprintf(stderr, "the host has no Vulkan GPU: nothing judged\n");
      return;
  }
  av::VulkanDriver driver;
  CHECK(driver.entry() == nullptr);
  for (std::uint32_t index = 0u; index < count; index++) {
      const av::PhysicalDeviceIdentity gpu(instance, devices[index]);
      CHECK(driver.find(gpu.uuid().raw()));
      CHECK(driver.entry() != nullptr);
      CHECK(driver.entry()(VK_NULL_HANDLE, "vkCreateInstance") != nullptr);
  }
  const std::uint8_t nobody[16] = {0xFFu, 0x01u};
  CHECK(!driver.find(nobody));
  CHECK(driver.entry() == nullptr);
  vkDestroyInstance(instance, nullptr); }
