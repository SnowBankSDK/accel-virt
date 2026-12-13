#include "icd/vulkan/memory_type_table.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/vulkan/placed_memory_types.hpp"

namespace av::icd {

MemoryTypeTable::MemoryTypeTable(Kmt &kmt, uint32_t adapter) : memory_(kmt, adapter), properties_(), shared_budget_(0u), placed_(0u)
{
    AV_SCOPE("MemoryTypeTable::MemoryTypeTable");
}

void MemoryTypeTable::clear()
{
    AV_SCOPE("MemoryTypeTable::clear");
    properties_ = VkPhysicalDeviceMemoryProperties();
    shared_budget_ = 0u;
    placed_ = 0u;
}

bool MemoryTypeTable::acceptable(const VkPhysicalDeviceMemoryProperties &host) const
{
    AV_SCOPE("MemoryTypeTable::acceptable");
    if (host.memoryTypeCount > VK_MAX_MEMORY_TYPES || host.memoryHeapCount > VK_MAX_MEMORY_HEAPS) return false;
    if (host.memoryHeapCount == 0u) return false;
    for (uint32_t type = 0u; type < host.memoryTypeCount; type++)
        if (host.memoryTypes[type].heapIndex >= host.memoryHeapCount) return false;
    return true;
}

MemorySegmentGroup MemoryTypeTable::group_of(const VkMemoryHeap &heap) const
{
    AV_SCOPE("MemoryTypeTable::group_of");
    return (heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u ? MemorySegmentGroup::local
                                                                : MemorySegmentGroup::non_local;
}

Status MemoryTypeTable::build(const VkPhysicalDeviceMemoryProperties &host)
{
    AV_SCOPE("MemoryTypeTable::build");
    clear();
    const Status read = memory_.read();
    if (read != Status::ok) return read;
    if (!acceptable(host)) return Status::malformed;

    properties_.memoryTypeCount = host.memoryTypeCount;
    for (uint32_t type = 0u; type < host.memoryTypeCount; type++) properties_.memoryTypes[type] = host.memoryTypes[type];
    properties_.memoryHeapCount = host.memoryHeapCount;
    const uint64_t shared_segment = memory_.shared_segment();
    for (uint32_t heap = 0u; heap < host.memoryHeapCount; heap++) {
        const bool shared = group_of(host.memoryHeaps[heap]) == MemorySegmentGroup::non_local;
        const bool capped = shared && shared_segment != 0u && shared_segment < host.memoryHeaps[heap].size;
        properties_.memoryHeaps[heap].flags = host.memoryHeaps[heap].flags;
        properties_.memoryHeaps[heap].size = capped ? shared_segment : host.memoryHeaps[heap].size;
    }
    shared_budget_ = memory_.budget(MemorySegmentGroup::non_local);
    placed_ = PlacedMemoryTypes(properties_).mask();
    return Status::ok;
}

void MemoryTypeTable::properties(VkPhysicalDeviceMemoryProperties &answer) const
{
    AV_SCOPE("MemoryTypeTable::properties");
    answer = properties_;
}

void MemoryTypeTable::budget(VkPhysicalDeviceMemoryBudgetPropertiesEXT &answer,
                             const VkPhysicalDeviceMemoryBudgetPropertiesEXT &hosted) const
{
    AV_SCOPE("MemoryTypeTable::budget");
    for (uint32_t heap = 0u; heap < VK_MAX_MEMORY_HEAPS; heap++) {
        const bool listed = heap < properties_.memoryHeapCount;
        const uint64_t adapter = listed ? memory_.usage(group_of(properties_.memoryHeaps[heap])) : 0u;
        const uint64_t usage = listed && hosted.heapUsage[heap] > adapter ? hosted.heapUsage[heap] : adapter;
        const uint64_t room =
            hosted.heapBudget[heap] > hosted.heapUsage[heap] ? hosted.heapBudget[heap] - hosted.heapUsage[heap] : 0u;
        const uint64_t wanted = usage > smallest_budget ? usage : smallest_budget;
        const uint64_t heap_size = listed ? properties_.memoryHeaps[heap].size : 0u;
        const uint64_t least = wanted < heap_size ? wanted : heap_size;
        uint64_t size = heap_size;
        if (listed && group_of(properties_.memoryHeaps[heap]) == MemorySegmentGroup::non_local && shared_budget_ != 0u &&
            shared_budget_ < size)
            size = shared_budget_;
        if (usage < size && room < size - usage) size = usage + room;
        answer.heapUsage[heap] = usage;
        answer.heapBudget[heap] = size < least ? least : size;
    }
}

bool MemoryTypeTable::host_visible(uint32_t type) const
{
    AV_SCOPE("MemoryTypeTable::host_visible");
    if (type >= properties_.memoryTypeCount) return false;
    return (properties_.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u;
}

bool MemoryTypeTable::placed(uint32_t type) const
{
    AV_SCOPE("MemoryTypeTable::placed");
    return type < properties_.memoryTypeCount && (placed_ & (1u << type)) != 0u;
}

// The heap a program reads may be smaller than the host's (the adapter's shared segment caps it), so the host would
// grant an allocation larger than the whole heap the program was told about.
bool MemoryTypeTable::holds(uint32_t type, uint64_t bytes) const
{
    AV_SCOPE("MemoryTypeTable::holds");
    if (type >= properties_.memoryTypeCount) return false;
    const uint32_t heap = properties_.memoryTypes[type].heapIndex;
    return heap < properties_.memoryHeapCount && bytes <= properties_.memoryHeaps[heap].size;
}

uint32_t MemoryTypeTable::lendable_types() const
{
    AV_SCOPE("MemoryTypeTable::lendable_types");
    constexpr VkMemoryPropertyFlags wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                             VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    uint32_t types = 0u;
    for (uint32_t type = 0u; type < properties_.memoryTypeCount; type++)
        if ((properties_.memoryTypes[type].propertyFlags & wanted) == wanted) types |= 1u << type;
    return types;
}

bool MemoryTypeTable::invariants_hold() const
{
    AV_SCOPE("MemoryTypeTable::invariants_hold");
    if (!memory_.invariants_hold()) return false;
    if (properties_.memoryTypeCount > VK_MAX_MEMORY_TYPES || properties_.memoryHeapCount > VK_MAX_MEMORY_HEAPS)
        return false;
    if (properties_.memoryHeapCount == 0u) return properties_.memoryTypeCount == 0u;
    for (uint32_t type = 0u; type < properties_.memoryTypeCount; type++)
        if (properties_.memoryTypes[type].heapIndex >= properties_.memoryHeapCount) return false;
    return true;
}

}
