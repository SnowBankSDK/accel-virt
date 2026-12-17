#ifndef AV_VULKAN_DRIVER_HPP
#define AV_VULKAN_DRIVER_HPP

#include <stdint.h>
#include <vulkan/vulkan_core.h>

namespace av {

// The library of the host's Vulkan driver for one GPU, held open so that an instance can load it and no other. The
// loader does not say which library a GPU came from: each one it has loaded is asked.
class VulkanDriver {
public:
    VulkanDriver();
    ~VulkanDriver();
    VulkanDriver(const VulkanDriver &) = delete;
    VulkanDriver &operator=(const VulkanDriver &) = delete;

    bool                      find(const uint8_t *uuid);
    void                      forget();
    PFN_vkGetInstanceProcAddr entry() const;

private:
    bool lists(const uint8_t *uuid) const;

    void                     *library_;
    PFN_vkGetInstanceProcAddr entry_;
};

}

#endif
