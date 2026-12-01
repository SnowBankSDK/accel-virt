#ifndef AV_HOST_MEMORY_TYPES_HPP
#define AV_HOST_MEMORY_TYPES_HPP

#include <vulkan/vulkan.h>

namespace av {

class HostMemoryTypes {
public:
    explicit HostMemoryTypes(const VkPhysicalDeviceMemoryProperties &properties);

    bool snoops() const;

private:
    VkPhysicalDeviceMemoryProperties properties_;
};

}

#endif
