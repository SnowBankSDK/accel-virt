#include "executor/vulkan/bound_descriptor_buffers.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

// A VkBufferUsageFlags2CreateInfo in the chain replaces the binding's own usage.
VkBufferUsageFlags2 usage_of(const VkDescriptorBufferBindingInfoEXT &info)
{
    AV_SCOPE("usage_of");
    for (const auto *link = static_cast<const VkBaseInStructure *>(info.pNext); link != nullptr; link = link->pNext)
        if (link->sType == VK_STRUCTURE_TYPE_BUFFER_USAGE_FLAGS_2_CREATE_INFO)
            return reinterpret_cast<const VkBufferUsageFlags2CreateInfo *>(link)->usage;
    return info.usage;
}

}

BoundDescriptorBuffers::BoundDescriptorBuffers(BlockSource &blocks) : buffers_(blocks, Pool::paged)
{
    AV_SCOPE("BoundDescriptorBuffers::BoundDescriptorBuffers");
}

// A bind replaces bindings 0 to count - 1 and leaves any binding past them as an earlier bind left it.
Status BoundDescriptorBuffers::bind(uint64_t buffer, const VkDescriptorBufferBindingInfoEXT *infos, uint32_t count)
{
    AV_SCOPE("BoundDescriptorBuffers::bind");
    if (buffer == 0u || count > most_bindings || (count != 0u && infos == nullptr)) return Status::invalid_parameter;
    if (count == 0u) return Status::ok;
    Bound *known = buffers_.find(buffer);
    if (known == nullptr) {
        uint32_t     slot = 0u;
        const Status kept = buffers_.insert(buffer, Bound{}, slot);
        if (kept != Status::ok) return kept;
        known = buffers_.at(slot);
    }
    for (uint32_t at = 0u; at < count; at++) {
        known->addresses_[at] = infos[at].address;
        known->usages_[at] = usage_of(infos[at]);
    }
    if (count > known->count_) known->count_ = count;
    return Status::ok;
}

bool BoundDescriptorBuffers::binding(uint64_t buffer, uint32_t index, uint64_t &address, VkBufferUsageFlags2 &usage) const
{
    AV_SCOPE("BoundDescriptorBuffers::binding");
    const Bound *const known = buffers_.find(buffer);
    if (known == nullptr || index >= known->count_) return false;
    address = known->addresses_[index];
    usage = known->usages_[index];
    return true;
}

void BoundDescriptorBuffers::forget(uint64_t buffer)
{
    AV_SCOPE("BoundDescriptorBuffers::forget");
    static_cast<void>(buffers_.erase(buffer));
}

void BoundDescriptorBuffers::clear()
{
    AV_SCOPE("BoundDescriptorBuffers::clear");
    buffers_.clear();
}

uint32_t BoundDescriptorBuffers::count() const
{
    AV_SCOPE("BoundDescriptorBuffers::count");
    return buffers_.count();
}

bool BoundDescriptorBuffers::invariants_hold() const
{
    AV_SCOPE("BoundDescriptorBuffers::invariants_hold");
    bool held = buffers_.invariants_hold();
    buffers_.for_each([&held](uint64_t, const Bound &bound) {
        if (bound.count_ == 0u || bound.count_ > most_bindings) held = false;
    });
    return held;
}

}
