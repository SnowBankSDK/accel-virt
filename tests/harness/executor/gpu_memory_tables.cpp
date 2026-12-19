#include "harness/executor/gpu_memory_tables.hpp"

namespace av {

namespace {

constexpr VkMemoryHeapFlags     local_heap = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
constexpr VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
constexpr VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr VkMemoryPropertyFlags cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
constexpr VkDeviceSize          gib = VkDeviceSize{1} << 30u;

}

void GpuMemoryTables::heap(VkPhysicalDeviceMemoryProperties &table, VkDeviceSize size, VkMemoryHeapFlags flags)
{
    table.memoryHeaps[table.memoryHeapCount++] = {size, flags};
}

void GpuMemoryTables::type(VkPhysicalDeviceMemoryProperties &table, uint32_t heap, VkMemoryPropertyFlags flags)
{
    table.memoryTypes[table.memoryTypeCount++] = {flags, heap};
}

VkPhysicalDeviceMemoryProperties GpuMemoryTables::lavapipe()
{
    VkPhysicalDeviceMemoryProperties table = {};
    heap(table, 117u * gib, local_heap);
    type(table, 0u, local | visible | cached);
    return table;
}

VkPhysicalDeviceMemoryProperties GpuMemoryTables::one_heap_four_types()
{
    VkPhysicalDeviceMemoryProperties table = {};
    heap(table, 5u * gib, local_heap);
    type(table, 0u, local);
    type(table, 0u, local | visible);
    type(table, 0u, local | visible | cached);
    type(table, 0u, local | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | cached);
    return table;
}

VkPhysicalDeviceMemoryProperties GpuMemoryTables::integrated_with_system_heap()
{
    VkPhysicalDeviceMemoryProperties table = {};
    heap(table, 22u * gib, 0u);
    heap(table, 44u * gib, local_heap);
    type(table, 1u, local);
    type(table, 1u, local);
    type(table, 0u, visible);
    type(table, 1u, local | visible);
    type(table, 1u, local | visible);
    type(table, 0u, visible | cached);
    return table;
}

VkPhysicalDeviceMemoryProperties GpuMemoryTables::discrete()
{
    VkPhysicalDeviceMemoryProperties table = {};
    heap(table, 8u * gib, local_heap);
    heap(table, 32u * gib, 0u);
    heap(table, gib / 4u, local_heap);
    type(table, 0u, local);
    type(table, 1u, visible);
    type(table, 1u, visible | cached);
    type(table, 2u, local | visible);
    return table;
}

VkPhysicalDeviceMemoryProperties GpuMemoryTables::discrete_resizable_bar()
{
    VkPhysicalDeviceMemoryProperties table = {};
    heap(table, 8u * gib, local_heap);
    heap(table, 32u * gib, 0u);
    type(table, 0u, local);
    type(table, 1u, visible);
    type(table, 1u, visible | cached);
    type(table, 0u, local | visible);
    return table;
}

}
