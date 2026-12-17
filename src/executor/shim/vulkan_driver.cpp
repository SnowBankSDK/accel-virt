#include "executor/shim/vulkan_driver.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/physical_device_identity.hpp"

#include <dlfcn.h>
#include <limits.h>
#include <link.h>
#include <string.h>
#include <vulkan/vulkan.h>

namespace av {

namespace {

constexpr const char *entry_name = "vk_icdGetInstanceProcAddr";

struct LoadedLibrary {
    uint32_t skipped;
    char     path[PATH_MAX];
};

}

VulkanDriver::VulkanDriver() : library_(nullptr), entry_(nullptr)
{
    AV_SCOPE("VulkanDriver::VulkanDriver");
}

VulkanDriver::~VulkanDriver()
{
    AV_SCOPE("VulkanDriver::~VulkanDriver");
    forget();
}

// The list is walked anew for each library: dl_iterate_phdr holds the dynamic linker's lock, under which nothing may be
// opened.
bool VulkanDriver::find(const uint8_t *uuid)
{
    AV_SCOPE("VulkanDriver::find");
    forget();
    for (uint32_t at = 0u;; at++) {
        LoadedLibrary asked = {at, {}};
        const int     found = dl_iterate_phdr(
            [](dl_phdr_info *library, size_t, void *context) {
                LoadedLibrary &wanted = *static_cast<LoadedLibrary *>(context);
                if (wanted.skipped-- != 0u) return 0;
                strncpy(wanted.path, library->dlpi_name, sizeof wanted.path - 1u);
                return 1;
            },
            &asked);
        if (found == 0) return false;
        if (asked.path[0] == '\0') continue;
        library_ = dlopen(asked.path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
        if (library_ == nullptr) continue;
        entry_ = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library_, entry_name));
        if (entry_ != nullptr && lists(uuid)) return true;
        forget();
    }
}

void VulkanDriver::forget()
{
    AV_SCOPE("VulkanDriver::forget");
    if (library_ != nullptr) dlclose(library_);
    library_ = nullptr;
    entry_ = nullptr;
}

PFN_vkGetInstanceProcAddr VulkanDriver::entry() const
{
    AV_SCOPE("VulkanDriver::entry");
    return entry_;
}

bool VulkanDriver::lists(const uint8_t *uuid) const
{
    AV_SCOPE("VulkanDriver::lists");
    constexpr uint32_t             most_devices = 16u;
    const char *const              extension = VK_LUNARG_DIRECT_DRIVER_LOADING_EXTENSION_NAME;
    VkDirectDriverLoadingInfoLUNARG driver = {};
    driver.sType = VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_INFO_LUNARG;
    driver.pfnGetInstanceProcAddr = entry_;
    VkDirectDriverLoadingListLUNARG alone = {};
    alone.sType = VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_LIST_LUNARG;
    alone.mode = VK_DIRECT_DRIVER_LOADING_MODE_EXCLUSIVE_LUNARG;
    alone.driverCount = 1u;
    alone.pDrivers = &driver;
    VkApplicationInfo application = {};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.apiVersion = (1u << 22) | (1u << 12);
    VkInstanceCreateInfo create = {};
    create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create.pNext = &alone;
    create.pApplicationInfo = &application;
    create.enabledExtensionCount = 1u;
    create.ppEnabledExtensionNames = &extension;
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&create, nullptr, &instance) != VK_SUCCESS) return false;
    VkPhysicalDevice devices[most_devices] = {};
    uint32_t         count = most_devices;
    bool             listed = false;
    if (vkEnumeratePhysicalDevices(instance, &count, devices) >= 0)
        for (uint32_t index = 0u; index < count && !listed; index++)
            listed = PhysicalDeviceIdentity(instance, devices[index]).is(uuid);
    vkDestroyInstance(instance, nullptr);
    return listed;
}

}
