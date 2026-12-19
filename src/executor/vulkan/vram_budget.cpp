#include "executor/vulkan/vram_budget.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/byte_ledger.hpp"

namespace av {

VramBudget::VramBudget(BlockSource &blocks)
    : host_(), rule_(), account_(), host_account_(), used_{}, allocations_(blocks, Pool::paged)
{
    AV_SCOPE("VramBudget::VramBudget");
}

void VramBudget::bind(ByteLedger *vram, ByteLedger *host)
{
    AV_SCOPE("VramBudget::bind");
    account_.bind(vram);
    host_account_.bind(host);
}

void VramBudget::reserve_from(SessionLease *lease)
{
    AV_SCOPE("VramBudget::reserve_from");
    account_.reserve_from(lease);
    host_account_.reserve_from(lease);
}

void VramBudget::learn(const VkPhysicalDeviceMemoryProperties &host)
{
    AV_SCOPE("VramBudget::learn");
    host_ = host;
    rule_.learn(host);
}

// The memory an application maps is its staging and readback memory, which is what system memory is for: where every
// heap is device local the rule charges it to the host's RAM, as on a GPU with a system heap. Counted as video memory, an
// application that had filled the video memory was refused the buffer it reads it through.
uint32_t VramBudget::pool_of(uint32_t heap, uint32_t host_type) const
{
    AV_SCOPE("VramBudget::pool_of");
    const bool mapped = host_type < host_.memoryTypeCount &&
                        (host_.memoryTypes[host_type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u;
    if (!mapped || !capped(heap)) return heap;
    LeaseRecord::Kind kind = LeaseRecord::Kind::device;
    return rule_.budget(host_type, MemoryBudgetRule::Pool::system, kind) && kind == LeaseRecord::Kind::host ? staging_pool
                                                                                                             : heap;
}

bool VramBudget::capped(uint32_t heap) const
{
    AV_SCOPE("VramBudget::capped");
    return rule_.video_heap(heap);
}

bool VramBudget::system(uint32_t heap) const
{
    AV_SCOPE("VramBudget::system");
    return heap == staging_pool || (heap < host_.memoryHeapCount && !capped(heap));
}

void VramBudget::clamp(VkPhysicalDeviceMemoryProperties &answer) const
{
    AV_SCOPE("VramBudget::clamp");
    const uint64_t cap = account_.advertised();
    const uint64_t host_cap = host_account_.advertised();
    for (uint32_t heap = 0u; heap < answer.memoryHeapCount && heap < VK_MAX_MEMORY_HEAPS; heap++) {
        const uint64_t limit = capped(heap) ? cap : host_cap;
        if (limit < answer.memoryHeaps[heap].size) answer.memoryHeaps[heap].size = limit;
    }
}

void VramBudget::clamp(VkPhysicalDeviceProperties2 &answer) const
{
    AV_SCOPE("VramBudget::clamp");
    VkPhysicalDeviceMemoryProperties view = host_;
    clamp(view);
    uint64_t largest = 0u;
    for (uint32_t heap = 0u; heap < view.memoryHeapCount && heap < VK_MAX_MEMORY_HEAPS; heap++)
        if (view.memoryHeaps[heap].size > largest) largest = view.memoryHeaps[heap].size;
    if (largest == 0u) return;
    for (auto *link = static_cast<VkBaseOutStructure *>(answer.pNext); link != nullptr; link = link->pNext) {
        switch (link->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES: {
            auto &limits = *reinterpret_cast<VkPhysicalDeviceMaintenance3Properties *>(link);
            if (limits.maxMemoryAllocationSize > largest) limits.maxMemoryAllocationSize = largest;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES: {
            auto &limits = *reinterpret_cast<VkPhysicalDeviceVulkan11Properties *>(link);
            if (limits.maxMemoryAllocationSize > largest) limits.maxMemoryAllocationSize = largest;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES: {
            auto &limits = *reinterpret_cast<VkPhysicalDeviceMaintenance4Properties *>(link);
            if (limits.maxBufferSize > largest) limits.maxBufferSize = largest;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES: {
            auto &limits = *reinterpret_cast<VkPhysicalDeviceVulkan13Properties *>(link);
            if (limits.maxBufferSize > largest) limits.maxBufferSize = largest;
            break;
        }
        default: break;
        }
    }
}

void VramBudget::report(VkPhysicalDeviceMemoryBudgetPropertiesEXT &budget) const
{
    AV_SCOPE("VramBudget::report");
    const uint64_t cap = account_.cap();
    const uint64_t held = account_.held();
    const uint64_t room = account_.admissible();
    const bool     host_bound = host_account_.bound();
    const uint64_t host_held = host_account_.held();
    const uint64_t host_room = host_account_.admissible();
    for (uint32_t heap = 0u; heap < VK_MAX_MEMORY_HEAPS; heap++) {
        if (heap >= host_.memoryHeapCount) {
            budget.heapBudget[heap] = 0u;
            budget.heapUsage[heap] = 0u;
            continue;
        }
        const bool     local = capped(heap);
        const uint64_t size = host_.memoryHeaps[heap].size;
        const uint64_t usage = local ? held : (host_bound ? host_held : used_[heap]);
        const uint64_t ceiling = local ? (usage >= cap || room >= cap - usage ? cap : usage + room)
                                       : (host_room > UINT64_MAX - usage ? UINT64_MAX : usage + host_room);
        const uint64_t limit = ceiling < size ? ceiling : size;
        budget.heapUsage[heap] = usage;
        budget.heapBudget[heap] = limit > usage ? limit : usage;
    }
}

bool VramBudget::admit(uint32_t heap, uint64_t size)
{
    AV_SCOPE("VramBudget::admit");
    if (heap > staging_pool) return true;
    if (capped(heap)) return account_.take(size);
    return !system(heap) || host_account_.take(size);
}

void VramBudget::refund(uint32_t heap, uint64_t size)
{
    AV_SCOPE("VramBudget::refund");
    if (heap > staging_pool) return;
    if (capped(heap)) account_.give(size);
    else if (system(heap)) host_account_.give(size);
}

Status VramBudget::commit(uint32_t heap, uint64_t memory, uint64_t size)
{
    AV_SCOPE("VramBudget::commit");
    if (heap > staging_pool) return Status::ok;
    uint32_t       slot = 0u;
    const Status   inserted = allocations_.insert(memory, Allocation{size, heap}, slot);
    if (inserted != Status::ok) return inserted;
    if (heap < VK_MAX_MEMORY_HEAPS) used_[heap] += size;
    return Status::ok;
}

void VramBudget::release(uint64_t memory)
{
    AV_SCOPE("VramBudget::release");
    Allocation gone = {};
    if (!allocations_.take(memory, gone)) return;
    if (gone.heap_ < VK_MAX_MEMORY_HEAPS) used_[gone.heap_] -= gone.size_;
    refund(gone.heap_, gone.size_);
}

void VramBudget::close()
{
    AV_SCOPE("VramBudget::close");
    static_cast<void>(account_.close());
    static_cast<void>(host_account_.close());
    // What was charged is given back whole, so no allocation of the session may be released again in the next.
    allocations_.clear();
    for (uint64_t &heap : used_) heap = 0u;
}

void VramBudget::write_off()
{
    AV_SCOPE("VramBudget::write_off");
    static_cast<void>(account_.write_off());
    static_cast<void>(host_account_.write_off());
    allocations_.clear();
    for (uint64_t &heap : used_) heap = 0u;
}

uint64_t VramBudget::held() const
{
    AV_SCOPE("VramBudget::held");
    return account_.held();
}

uint64_t VramBudget::host_held() const
{
    AV_SCOPE("VramBudget::host_held");
    return host_account_.held();
}

uint64_t VramBudget::used(uint32_t heap) const
{
    AV_SCOPE("VramBudget::used");
    return heap < VK_MAX_MEMORY_HEAPS ? used_[heap] : 0u;
}

bool VramBudget::invariants_hold() const
{
    AV_SCOPE("VramBudget::invariants_hold");
    uint64_t total = 0u;
    for (uint32_t heap = 0u; heap < VK_MAX_MEMORY_HEAPS; heap++) total += used_[heap];
    uint64_t held = 0u;
    allocations_.for_each([&held](uint64_t, const Allocation &one) { held += one.size_; });
    return total == held && allocations_.invariants_hold();
}

}
