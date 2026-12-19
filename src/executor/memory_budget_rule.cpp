#include "executor/memory_budget_rule.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

MemoryBudgetRule::MemoryBudgetRule() : gpu_{}, system_heap_(false)
{
    AV_SCOPE("MemoryBudgetRule::MemoryBudgetRule");
}

void MemoryBudgetRule::learn(const VkPhysicalDeviceMemoryProperties &gpu)
{
    AV_SCOPE("MemoryBudgetRule::learn");
    gpu_ = gpu;
    system_heap_ = false;
    for (uint32_t heap = 0u; heap < gpu_.memoryHeapCount; heap++)
        if (!device_local_heap(heap)) system_heap_ = true;
}

bool MemoryBudgetRule::knows(uint32_t type) const
{
    AV_SCOPE("MemoryBudgetRule::knows");
    return type < gpu_.memoryTypeCount;
}

LeaseRecord::Kind MemoryBudgetRule::budget(uint32_t type, Pool pool) const
{
    AV_SCOPE("MemoryBudgetRule::budget");
    if (!knows(type)) return LeaseRecord::Kind::host;
    return heap_budget(gpu_.memoryTypes[type].heapIndex, pool);
}

LeaseRecord::Kind MemoryBudgetRule::heap_budget(uint32_t heap, Pool pool) const
{
    AV_SCOPE("MemoryBudgetRule::heap_budget");
    if (!device_local_heap(heap)) return LeaseRecord::Kind::host;
    return system_heap_ || pool == Pool::video ? LeaseRecord::Kind::device : LeaseRecord::Kind::host;
}

uint64_t MemoryBudgetRule::video_bytes() const
{
    AV_SCOPE("MemoryBudgetRule::video_bytes");
    uint64_t bytes = 0u;
    for (uint32_t heap = 0u; heap < gpu_.memoryHeapCount; heap++)
        if (device_local_heap(heap)) bytes += gpu_.memoryHeaps[heap].size;
    return bytes;
}

bool MemoryBudgetRule::device_local_heap(uint32_t heap) const
{
    AV_SCOPE("MemoryBudgetRule::device_local_heap");
    return heap < gpu_.memoryHeapCount && (gpu_.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u;
}

}
