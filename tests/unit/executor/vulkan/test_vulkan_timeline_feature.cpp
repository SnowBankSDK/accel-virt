#include "executor/vulkan/vulkan_timeline_feature.hpp"
#include "harness/framework/test_registry.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>

using av::VulkanTimelineFeature;

namespace {

struct ExtensionDriver {
    const char   *listed[4] = {};
    std::uint32_t count = 0u;
    std::uint32_t reported = 0u;
    VkResult      result = VK_SUCCESS;
};

ExtensionDriver extensions;

const VkPhysicalDevice physical = reinterpret_cast<VkPhysicalDevice>(std::uintptr_t{0x200u});

void offer(const char *first, const char *second = nullptr)
{ extensions = ExtensionDriver{};
  extensions.listed[0] = first;
  extensions.count = 1u;
  if (second != nullptr) extensions.listed[extensions.count++] = second;
  extensions.reported = extensions.count; }

}

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char *, uint32_t *count,
                                                                    VkExtensionProperties *properties)
{ if (extensions.result != VK_SUCCESS) return extensions.result;
  if (properties == nullptr) {
      *count = extensions.reported;
      return VK_SUCCESS;
  }
  const std::uint32_t written = *count < extensions.count ? *count : extensions.count;
  for (std::uint32_t at = 0u; at < written; at++) {
      properties[at] = {};
      std::strncpy(properties[at].extensionName, extensions.listed[at], VK_MAX_EXTENSION_NAME_SIZE - 1u);
  }
  *count = written;
  return VK_SUCCESS; }

}

TEST(vulkan_timeline_feature, a_device_offers_timelines_only_when_it_lists_the_extension)
{ const VulkanTimelineFeature feature;
  offer(VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
  CHECK(feature.offered_by(physical));
  offer(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
  CHECK(!feature.offered_by(physical)); }

TEST(vulkan_timeline_feature, a_device_that_fails_the_query_lists_nothing_or_lists_too_much_does_not_offer_timelines)
{ const VulkanTimelineFeature feature;
  offer(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
  extensions.result = VK_ERROR_INITIALIZATION_FAILED;
  CHECK(!feature.offered_by(physical));
  offer(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
  extensions.reported = 0u;
  CHECK(!feature.offered_by(physical));
  offer(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
  extensions.reported = 513u;
  CHECK(!feature.offered_by(physical)); }

TEST(vulkan_timeline_feature, a_create_with_no_feature_struct_gets_one_chained_in_front_of_the_guest_chain)
{ VulkanTimelineFeature feature;
  VkPhysicalDeviceFeatures2 guest = {};
  guest.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  VkDeviceCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  create.pNext = &guest;
  CHECK(feature.apply(create));
  const auto *added = static_cast<const VkPhysicalDeviceTimelineSemaphoreFeatures *>(create.pNext);
  CHECK_EQ(static_cast<int>(added->sType), static_cast<int>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES));
  CHECK_EQ(added->timelineSemaphore, VK_TRUE);
  CHECK(added->pNext == &guest); }

TEST(vulkan_timeline_feature, a_create_that_already_names_the_feature_struct_has_it_switched_on_and_gets_no_second_one)
{ VulkanTimelineFeature feature;
  VkPhysicalDeviceVulkan12Features vulkan12 = {};
  vulkan12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  VkDeviceCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  create.pNext = &vulkan12;
  CHECK(feature.apply(create));
  CHECK(create.pNext == &vulkan12);
  CHECK_EQ(vulkan12.timelineSemaphore, VK_TRUE);
  VkPhysicalDeviceTimelineSemaphoreFeatures timeline = {};
  timeline.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
  VkPhysicalDeviceFeatures2 base = {};
  base.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  base.pNext = &timeline;
  create.pNext = &base;
  CHECK(feature.apply(create));
  CHECK(create.pNext == &base);
  CHECK(base.pNext == &timeline);
  CHECK_EQ(timeline.timelineSemaphore, VK_TRUE); }
