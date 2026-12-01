#ifndef AV_PLACED_MEMORY_TYPES_HPP
#define AV_PLACED_MEMORY_TYPES_HPP

#include <stdint.h>

#include <vulkan/vulkan_core.h>

namespace av {

class PlacedMemoryTypes {
public:
    explicit PlacedMemoryTypes(const VkPhysicalDeviceMemoryProperties &properties);

    uint32_t mask() const;

private:
    uint32_t mask_;
};

}

#endif
