#include "executor/memory_budget_rule.hpp"
#include "executor/shim/vulkan_vram_budget.hpp"
#include "harness/framework/test_registry.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstdio>

namespace {

void driver_budget(VkPhysicalDevice physical, std::uint64_t &local, std::uint64_t &other)
{
    VkPhysicalDeviceMemoryBudgetPropertiesEXT reported = {};
    reported.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
    VkPhysicalDeviceMemoryProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
    properties.pNext = &reported;
    vkGetPhysicalDeviceMemoryProperties2(physical, &properties);
    local = 0u;
    other = 0u;
    for (std::uint32_t heap = 0u; heap < properties.memoryProperties.memoryHeapCount; heap++) {
        if ((properties.memoryProperties.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u)
            local += reported.heapBudget[heap];
        else other += reported.heapBudget[heap];
    }
}

}

TEST(vulkan_vram_budget_device, the_budget_followed_is_the_drivers_budget_of_the_heaps_the_rule_names_video_memory)
{
    VkApplicationInfo application = {};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.apiVersion = (1u << 22) | (1u << 12);
    VkInstanceCreateInfo create = {};
    create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&create, nullptr, &instance) != VK_SUCCESS) {
        std::fprintf(stderr, "no Vulkan instance here: nothing judged\n");
        return;
    }
    VkPhysicalDevice devices[8] = {};
    std::uint32_t    count = 8u;
    CHECK(vkEnumeratePhysicalDevices(instance, &count, devices) >= 0);
    if (count == 0u) std::fprintf(stderr, "no Vulkan device here: nothing judged\n");
    for (std::uint32_t at = 0u; at < count; at++) {
        VkPhysicalDeviceMemoryProperties memory = {};
        vkGetPhysicalDeviceMemoryProperties(devices[at], &memory);
        av::MemoryBudgetRule rule;
        rule.learn(memory);
        av::VulkanVramBudget source;
        source.bind(devices[at], rule);
        std::uint64_t budget = 0u, usage = 0u, local = 0u, other = 0u;
        CHECK(source.device_local(budget, usage));
        driver_budget(devices[at], local, other);
        const std::uint64_t slack = local / 100u;
        std::fprintf(stderr, "device %u: video memory budget %llu, the driver's device-local heaps %llu, other heaps %llu\n",
                     at, static_cast<unsigned long long>(budget), static_cast<unsigned long long>(local),
                     static_cast<unsigned long long>(other));
        CHECK(budget <= local + slack);
        CHECK(budget + slack >= local);
    }
    vkDestroyInstance(instance, nullptr);
}
