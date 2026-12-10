#ifndef AV_GPU_MEMORY_TABLES_HPP
#define AV_GPU_MEMORY_TABLES_HPP

#include <vulkan/vulkan_core.h>

namespace av {

class GpuMemoryTables {
public:
    static VkPhysicalDeviceMemoryProperties lavapipe();
    static VkPhysicalDeviceMemoryProperties one_heap_four_types();
    static VkPhysicalDeviceMemoryProperties integrated_with_system_heap();
    static VkPhysicalDeviceMemoryProperties discrete();
    static VkPhysicalDeviceMemoryProperties discrete_resizable_bar();

private:
    static void heap(VkPhysicalDeviceMemoryProperties &table, VkDeviceSize size, VkMemoryHeapFlags flags);
    static void type(VkPhysicalDeviceMemoryProperties &table, uint32_t heap, VkMemoryPropertyFlags flags);
};

}

#endif
