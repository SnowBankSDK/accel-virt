#include "executor/vulkan/dynamic_buffer_ranges.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/vulkan/vulkan_addresses.hpp"
#include "executor/vulkan/vulkan_set_layouts.hpp"

namespace av {

namespace {

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

bool dynamic(VkDescriptorType type)
{
    AV_SCOPE("dynamic");
    return type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
}

}

DynamicBufferRanges::DynamicBufferRanges(BlockSource &blocks, const VulkanAddresses &buffers,
                                         const VulkanSetLayouts &layouts)
    : buffers_(buffers), layouts_(layouts), blocks_(blocks), pool_(blocks), sets_(blocks, Pool::paged),
      staged_(blocks, Pool::paged)
{
    AV_SCOPE("DynamicBufferRanges::DynamicBufferRanges");
}

DynamicBufferRanges::Set::Set(BlockSource &blocks, uint64_t device) : ranges_(blocks, Pool::paged), device_(device)
{
    AV_SCOPE("DynamicBufferRanges::Set::Set");
}

// A set starts with every dynamic descriptor unwritten: a slot naming no buffer reads nothing, whatever offset it is
// bound with. A set whose layout has no dynamic descriptor needs no entry.
Status DynamicBufferRanges::take(uint64_t set, uint64_t device)
{
    AV_SCOPE("DynamicBufferRanges::take");
    forget(set);
    uint32_t                     variable = 0u;
    const VulkanSetLayout *const layout = layouts_.of_set(set, variable);
    if (layout == nullptr) return Status::invalid_parameter;
    const uint32_t count = layout->dynamics();
    if (count == 0u) return Status::ok;
    Set *kept = nullptr;
    if (pool_.create(kept, blocks_, device) != Status::ok) return Status::no_memory;
    Status   held = kept->ranges_.resize(count, Range{0u, 0u, 0u});
    uint32_t slot = 0u;
    if (held == Status::ok) held = sets_.insert(set, kept, slot);
    if (held != Status::ok) static_cast<void>(pool_.destroy(kept));
    return held;
}

void DynamicBufferRanges::forget(uint64_t set)
{
    AV_SCOPE("DynamicBufferRanges::forget");
    Set *kept = nullptr;
    if (sets_.take(set, kept)) static_cast<void>(pool_.destroy(kept));
}

void DynamicBufferRanges::forget_device(uint64_t device)
{
    AV_SCOPE("DynamicBufferRanges::forget_device");
    sets_.erase_if([&](uint64_t, Set *&kept) {
        if (kept->device_ != device) return false;
        static_cast<void>(pool_.destroy(kept));
        return true;
    });
}

void DynamicBufferRanges::clear()
{
    AV_SCOPE("DynamicBufferRanges::clear");
    staged_.clear();
    sets_.clear();
    pool_.destroy_all();
}

// The writes were admitted against their sets' layouts, so each names consecutive descriptors its set holds.
void DynamicBufferRanges::written(const VkWriteDescriptorSet *writes, uint32_t count)
{
    AV_SCOPE("DynamicBufferRanges::written");
    for (uint32_t index = 0u; index < count; index++) {
        const VkWriteDescriptorSet &write = writes[index];
        if (!dynamic(write.descriptorType) || write.pBufferInfo == nullptr) continue;
        uint32_t                     variable = 0u;
        const VulkanSetLayout *const layout = layouts_.of_set(number(write.dstSet), variable);
        VulkanSetLayout::Place       at{write.dstBinding, write.dstArrayElement};
        for (uint32_t step = 0u; layout != nullptr && step < write.descriptorCount; step++) {
            if (!(step == 0u ? layout->settle(at, variable) : layout->next(at, variable))) break;
            uint32_t     slot = 0u;
            Range *const kept = slot_of(number(write.dstSet), at.binding_, at.element_, slot);
            const VkDescriptorBufferInfo &info = write.pBufferInfo[step];
            if (kept != nullptr) *kept = Range{number(info.buffer), info.offset, info.range};
        }
    }
}

void DynamicBufferRanges::copied(const VkCopyDescriptorSet *copies, uint32_t count)
{
    AV_SCOPE("DynamicBufferRanges::copied");
    for (uint32_t index = 0u; index < count; index++) {
        const VkCopyDescriptorSet   &copy = copies[index];
        uint32_t                     from_variable = 0u;
        uint32_t                     to_variable = 0u;
        const VulkanSetLayout *const from = layouts_.of_set(number(copy.srcSet), from_variable);
        const VulkanSetLayout *const to = layouts_.of_set(number(copy.dstSet), to_variable);
        if (from == nullptr || to == nullptr) continue;
        VulkanSetLayout::Place source{copy.srcBinding, copy.srcArrayElement};
        VulkanSetLayout::Place target{copy.dstBinding, copy.dstArrayElement};
        for (uint32_t step = 0u; step < copy.descriptorCount; step++) {
            const bool placed = step == 0u ? from->settle(source, from_variable) && to->settle(target, to_variable)
                                           : from->next(source, from_variable) && to->next(target, to_variable);
            if (!placed) break;
            uint32_t     slot = 0u;
            Range *const read = slot_of(number(copy.srcSet), source.binding_, source.element_, slot);
            Range *const kept = slot_of(number(copy.dstSet), target.binding_, target.element_, slot);
            if (read != nullptr && kept != nullptr) *kept = *read;
        }
    }
}

// A template update is judged descriptor by descriptor and may be refused part way, so what it writes is kept aside
// until the whole update has reached the driver.
Status DynamicBufferRanges::stage(uint64_t set, uint32_t binding, uint32_t element, uint64_t buffer, uint64_t offset,
                                  uint64_t range)
{
    AV_SCOPE("DynamicBufferRanges::stage");
    uint32_t slot = 0u;
    if (slot_of(set, binding, element, slot) == nullptr) return Status::ok;
    return staged_.append(Staged{set, slot, Range{buffer, offset, range}});
}

void DynamicBufferRanges::commit()
{
    AV_SCOPE("DynamicBufferRanges::commit");
    for (uint32_t index = 0u; index < staged_.size(); index++) {
        const Staged      &write = staged_.at(index);
        Set *const *const kept = sets_.find(write.set_);
        if (kept != nullptr && write.slot_ < (*kept)->ranges_.size()) (*kept)->ranges_.at(write.slot_) = write.range_;
    }
    staged_.clear();
}

void DynamicBufferRanges::drop()
{
    AV_SCOPE("DynamicBufferRanges::drop");
    staged_.clear();
}

// The sets' layouts were checked to take exactly offset_count dynamic offsets, consumed set by set in order.
bool DynamicBufferRanges::bound(const VkDescriptorSet *sets, uint32_t count, const uint32_t *offsets,
                                uint32_t offset_count) const
{
    AV_SCOPE("DynamicBufferRanges::bound");
    uint32_t used = 0u;
    for (uint32_t index = 0u; index < count; index++) {
        uint32_t                     variable = 0u;
        const VulkanSetLayout *const layout = layouts_.of_set(number(sets[index]), variable);
        const uint32_t               dynamics = layout != nullptr ? layout->dynamics() : 0u;
        if (dynamics == 0u) continue;
        if (dynamics > offset_count - used || offsets == nullptr) return false;
        const Set *const *const kept = sets_.find(number(sets[index]));
        if (kept == nullptr || (*kept)->ranges_.size() != dynamics || !fits(**kept, offsets + used)) return false;
        used += dynamics;
    }
    return true;
}

// A range written as VK_WHOLE_SIZE runs from the descriptor's offset to the buffer's end, and the bind moves its
// start by the dynamic offset without shortening it.
bool DynamicBufferRanges::fits(const Set &set, const uint32_t *offsets) const
{
    AV_SCOPE("DynamicBufferRanges::fits");
    for (uint32_t index = 0u; index < set.ranges_.size(); index++) {
        const Range &range = set.ranges_.at(index);
        if (range.buffer_ == 0u) continue;
        uint64_t bytes = range.range_;
        if (bytes == VK_WHOLE_SIZE && !buffers_.room_in(range.buffer_, range.offset_, bytes)) return false;
        uint64_t start = 0u;
        if (__builtin_add_overflow(range.offset_, uint64_t{offsets[index]}, &start) ||
            !buffers_.range_held(range.buffer_, start, bytes))
            return false;
    }
    return true;
}

DynamicBufferRanges::Range *DynamicBufferRanges::slot_of(uint64_t set, uint32_t binding, uint32_t element,
                                                         uint32_t &slot)
{
    AV_SCOPE("DynamicBufferRanges::slot_of");
    uint32_t                     variable = 0u;
    const VulkanSetLayout *const layout = layouts_.of_set(set, variable);
    Set *const *const            kept = sets_.find(set);
    if (layout == nullptr || kept == nullptr || !layout->dynamic_slot(VulkanSetLayout::Place{binding, element}, slot) ||
        slot >= (*kept)->ranges_.size())
        return nullptr;
    return &(*kept)->ranges_.at(slot);
}

uint32_t DynamicBufferRanges::sets() const
{
    AV_SCOPE("DynamicBufferRanges::sets");
    return sets_.count();
}

uint32_t DynamicBufferRanges::staged() const
{
    AV_SCOPE("DynamicBufferRanges::staged");
    return staged_.size();
}

bool DynamicBufferRanges::invariants_hold() const
{
    AV_SCOPE("DynamicBufferRanges::invariants_hold");
    bool sound = sets_.invariants_hold() && staged_.invariants_hold() && pool_.live() == sets_.count();
    sets_.for_each([&sound](uint64_t, Set *const &kept) { sound = sound && kept->ranges_.invariants_hold(); });
    return sound;
}

}
