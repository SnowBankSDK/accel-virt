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

// False for a memory type the GPU does not have: the rule names no budget for it, and nothing is charged.
bool MemoryBudgetRule::budget(uint32_t type, Pool pool, LeaseRecord::Kind &kind) const
{
    AV_SCOPE("MemoryBudgetRule::budget");
    if (type >= gpu_.memoryTypeCount) return false;
    return heap_budget(gpu_.memoryTypes[type].heapIndex, pool, kind);
}

// False for a heap the GPU does not have.
bool MemoryBudgetRule::heap_budget(uint32_t heap, Pool pool, LeaseRecord::Kind &kind) const
{
    AV_SCOPE("MemoryBudgetRule::heap_budget");
    if (heap >= gpu_.memoryHeapCount) return false;
    if (!device_local_heap(heap)) kind = LeaseRecord::Kind::host;
    else kind = system_heap_ || pool == Pool::video ? LeaseRecord::Kind::device : LeaseRecord::Kind::host;
    return true;
}

bool MemoryBudgetRule::video_heap(uint32_t heap) const
{
    AV_SCOPE("MemoryBudgetRule::video_heap");
    LeaseRecord::Kind kind = LeaseRecord::Kind::host;
    return heap_budget(heap, Pool::video, kind) && kind == LeaseRecord::Kind::device;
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
