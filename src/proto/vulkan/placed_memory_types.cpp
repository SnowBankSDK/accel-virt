#include "proto/vulkan/placed_memory_types.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

PlacedMemoryTypes::PlacedMemoryTypes(const VkPhysicalDeviceMemoryProperties &properties) : mask_(0u)
{
    AV_SCOPE("PlacedMemoryTypes::PlacedMemoryTypes");
    const uint32_t count = properties.memoryTypeCount < VK_MAX_MEMORY_TYPES ? properties.memoryTypeCount : VK_MAX_MEMORY_TYPES;
    for (uint32_t type = 0u; type < count; type++) {
        const VkMemoryType &kind = properties.memoryTypes[type];
        if ((kind.propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0u) continue;
        for (uint32_t other = 0u; other < count; other++) {
            if (other == type) continue;
            const VkMemoryType &twin = properties.memoryTypes[other];
            if (twin.heapIndex == kind.heapIndex && twin.propertyFlags == kind.propertyFlags) {
                mask_ |= 1u << type;
                break;
            }
        }
    }
}

uint32_t PlacedMemoryTypes::mask() const
{
    AV_SCOPE("PlacedMemoryTypes::mask");
    return mask_;
}

}
