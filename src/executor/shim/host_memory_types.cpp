#include "executor/shim/host_memory_types.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

HostMemoryTypes::HostMemoryTypes(const VkPhysicalDeviceMemoryProperties &properties) : properties_(properties)
{
    AV_SCOPE("HostMemoryTypes::HostMemoryTypes");
}

bool HostMemoryTypes::snoops() const
{
    AV_SCOPE("HostMemoryTypes::snoops");
    constexpr VkMemoryPropertyFlags snooped =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    for (uint32_t type = 0u; type < properties_.memoryTypeCount; type++)
        if ((properties_.memoryTypes[type].propertyFlags & snooped) == snooped) return true;
    return false;
}

}
