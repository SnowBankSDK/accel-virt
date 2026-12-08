#include "executor/vulkan/vulkan_set_layout.hpp"

#include "core/support/sorted_search.hpp"
#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t inline_block_bit = 1u << 11u;
constexpr uint32_t acceleration_structure_bit = 1u << 12u;
constexpr uint32_t mutable_bit = 1u << 13u;
constexpr uint32_t dynamic_bits = (1u << VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) |
                                  (1u << VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC);
constexpr uint32_t mutable_members = ((1u << (VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT + 1)) - 1u) & ~dynamic_bits;
constexpr uint32_t handleless_bits = inline_block_bit;
constexpr uint32_t block_alignment = 4u;

uint32_t type_bit(VkDescriptorType type)
{
    AV_SCOPE("type_bit");
    if (type >= VK_DESCRIPTOR_TYPE_SAMPLER && type <= VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT)
        return 1u << static_cast<uint32_t>(type);
    switch (type) {
    case VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK: return inline_block_bit;
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR: return acceleration_structure_bit;
    case VK_DESCRIPTOR_TYPE_MUTABLE_EXT: return mutable_bit;
    default: return 0u;
    }
}

const VkBaseInStructure *chained(const void *next, VkStructureType type)
{
    AV_SCOPE("chained");
    for (auto *link = static_cast<const VkBaseInStructure *>(next); link != nullptr; link = link->pNext)
        if (link->sType == type) return link;
    return nullptr;
}

bool infos_present(const VkWriteDescriptorSet &write)
{
    AV_SCOPE("infos_present");
    switch (write.descriptorType) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: return write.pImageInfo != nullptr;
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: return write.pTexelBufferView != nullptr;
    case VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK: {
        const auto *const block = reinterpret_cast<const VkWriteDescriptorSetInlineUniformBlock *>(
            chained(write.pNext, VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_INLINE_UNIFORM_BLOCK));
        return block != nullptr && block->dataSize == write.descriptorCount && block->pData != nullptr;
    }
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR: {
        const auto *const structures = reinterpret_cast<const VkWriteDescriptorSetAccelerationStructureKHR *>(
            chained(write.pNext, VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR));
        return structures != nullptr && structures->accelerationStructureCount == write.descriptorCount &&
               structures->pAccelerationStructures != nullptr;
    }
    default: return write.pBufferInfo != nullptr;
    }
}

}

VulkanSetLayout::VulkanSetLayout(BlockSource &blocks, uint64_t device)
    : bindings_(blocks, Pool::paged), device_(device), footprint_(0u), users_(0u), pushed_(false), buffered_(false)
{
    AV_SCOPE("VulkanSetLayout::VulkanSetLayout");
}

Status VulkanSetLayout::take(const VkDescriptorSetLayoutCreateInfo &create)
{
    AV_SCOPE("VulkanSetLayout::take");
    bindings_.clear();
    pushed_ = (create.flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) != 0u;
    if (create.pBindings == nullptr && create.bindingCount != 0u) return Status::invalid_parameter;
    const auto *const flags = reinterpret_cast<const VkDescriptorSetLayoutBindingFlagsCreateInfo *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO));
    const auto *const lists = reinterpret_cast<const VkMutableDescriptorTypeCreateInfoEXT *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_MUTABLE_DESCRIPTOR_TYPE_CREATE_INFO_EXT));
    const uint32_t flagged = flags != nullptr ? flags->bindingCount : 0u;
    if (flagged != 0u && (flagged != create.bindingCount || flags->pBindingFlags == nullptr))
        return Status::invalid_parameter;
    const uint32_t listed =
        lists != nullptr && lists->pMutableDescriptorTypeLists != nullptr ? lists->mutableDescriptorTypeListCount : 0u;
    Status kept = bindings_.reserve(create.bindingCount);
    for (uint32_t index = 0u; index < create.bindingCount && kept == Status::ok; index++)
        kept = bind(create.pBindings[index], index < flagged ? flags->pBindingFlags[index] : 0u,
                    index < listed ? &lists->pMutableDescriptorTypeLists[index] : nullptr);
    if (kept == Status::ok) kept = order();
    if (kept != Status::ok) bindings_.clear();
    return kept;
}

Status VulkanSetLayout::bind(const VkDescriptorSetLayoutBinding &named, VkDescriptorBindingFlags flags,
                             const VkMutableDescriptorTypeListEXT *list)
{
    AV_SCOPE("VulkanSetLayout::bind");
    const VkDescriptorType type = named.descriptorType;
    const uint32_t         bit = type_bit(type);
    if (bit == 0u) return Status::not_supported;
    if ((bit & dynamic_bits) != 0u && (pushed_ || (flags & VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT) != 0u))
        return Status::invalid_parameter;
    uint32_t held = 0u;
    if (type == VK_DESCRIPTOR_TYPE_MUTABLE_EXT) {
        if (list == nullptr || list->descriptorTypeCount == 0u || list->pDescriptorTypes == nullptr)
            return Status::invalid_parameter;
        for (uint32_t index = 0u; index < list->descriptorTypeCount; index++) {
            const uint32_t member = type_bit(list->pDescriptorTypes[index]);
            if ((member & (mutable_members | acceleration_structure_bit)) == 0u) return Status::invalid_parameter;
            held |= member;
        }
    }
    const bool sampled = type == VK_DESCRIPTOR_TYPE_SAMPLER || type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    return bindings_.append(Binding{named.binding, named.descriptorCount, type, named.stageFlags, flags, held,
                                    sampled && named.pImmutableSamplers != nullptr && named.descriptorCount != 0u});
}

void VulkanSetLayout::sift(uint32_t root, uint32_t end)
{
    AV_SCOPE("VulkanSetLayout::sift");
    for (uint32_t at = root;;) {
        uint32_t       largest = at;
        const uint64_t left = uint64_t{at} * 2u + 1u;
        const uint64_t right = left + 1u;
        if (left < end && bindings_.at(static_cast<uint32_t>(left)).binding_ > bindings_.at(largest).binding_)
            largest = static_cast<uint32_t>(left);
        if (right < end && bindings_.at(static_cast<uint32_t>(right)).binding_ > bindings_.at(largest).binding_)
            largest = static_cast<uint32_t>(right);
        if (largest == at) return;
        const Binding moved = bindings_.at(at);
        bindings_.at(at) = bindings_.at(largest);
        bindings_.at(largest) = moved;
        at = largest;
    }
}

Status VulkanSetLayout::order()
{
    AV_SCOPE("VulkanSetLayout::order");
    const uint32_t size = bindings_.size();
    for (uint32_t root = size / 2u; root > 0u; root--) sift(root - 1u, size);
    for (uint32_t end = size; end > 1u; end--) {
        const Binding largest = bindings_.at(0u);
        bindings_.at(0u) = bindings_.at(end - 1u);
        bindings_.at(end - 1u) = largest;
        sift(0u, end - 1u);
    }
    for (uint32_t index = 1u; index < size; index++)
        if (bindings_.at(index).binding_ == bindings_.at(index - 1u).binding_) return Status::invalid_parameter;
    for (uint32_t index = 0u; index + 1u < size; index++)
        if ((bindings_.at(index).flags_ & VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT) != 0u)
            return Status::invalid_parameter;
    return Status::ok;
}

uint32_t VulkanSetLayout::index_of(uint32_t binding) const
{
    AV_SCOPE("VulkanSetLayout::index_of");
    return SortedSearch<Binding, &Binding::binding_>(bindings_).exact(binding);
}

uint32_t VulkanSetLayout::count_of(uint32_t index, uint32_t variable) const
{
    AV_SCOPE("VulkanSetLayout::count_of");
    const Binding &named = bindings_.at(index);
    return (named.flags_ & VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT) != 0u ? variable : named.count_;
}

bool VulkanSetLayout::alike(const Binding &first, const Binding &second) const
{
    AV_SCOPE("VulkanSetLayout::alike");
    return first.type_ == second.type_ && first.stages_ == second.stages_ && first.flags_ == second.flags_ &&
           first.mutable_ == second.mutable_ && !first.immutable_ && !second.immutable_;
}

bool VulkanSetLayout::takes(uint32_t index, VkDescriptorType type) const
{
    AV_SCOPE("VulkanSetLayout::takes");
    const Binding &named = bindings_.at(index);
    return named.type_ == type ||
           (named.type_ == VK_DESCRIPTOR_TYPE_MUTABLE_EXT && (named.mutable_ & type_bit(type)) != 0u);
}

bool VulkanSetLayout::reaches(const Place &at, uint32_t count, uint32_t variable) const
{
    AV_SCOPE("VulkanSetLayout::reaches");
    const uint32_t first = index_of(at.binding_);
    if (first == bindings_.size()) return false;
    if (count == 0u) return true;
    if (count_of(first, variable) == 0u) return false;
    uint64_t left = uint64_t{at.element_} + count;
    for (uint32_t index = first; index < bindings_.size(); index++) {
        const uint32_t held = count_of(index, variable);
        if (held == 0u) continue;
        if (index != first && !alike(bindings_.at(first), bindings_.at(index))) return false;
        if (left <= held) return true;
        left -= held;
    }
    return false;
}

bool VulkanSetLayout::four_aligned(uint32_t first, uint32_t second, uint32_t third) const
{
    AV_SCOPE("VulkanSetLayout::four_aligned");
    return (first | second | third) % block_alignment == 0u;
}

bool VulkanSetLayout::admits(const VkWriteDescriptorSet &write, uint32_t variable) const
{
    AV_SCOPE("VulkanSetLayout::admits");
    const VkDescriptorType type = write.descriptorType;
    if (type == VK_DESCRIPTOR_TYPE_MUTABLE_EXT || type_bit(type) == 0u || write.descriptorCount == 0u) return false;
    if (!reaches(Place{write.dstBinding, write.dstArrayElement}, write.descriptorCount, variable) ||
        !takes(index_of(write.dstBinding), type))
        return false;
    if (type == VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK &&
        !four_aligned(write.dstArrayElement, write.descriptorCount, 0u))
        return false;
    return infos_present(write);
}

bool VulkanSetLayout::admits(const VkCopyDescriptorSet &copy, uint32_t variable, const VulkanSetLayout &source,
                             uint32_t source_variable) const
{
    AV_SCOPE("VulkanSetLayout::admits");
    if (!source.reaches(Place{copy.srcBinding, copy.srcArrayElement}, copy.descriptorCount, source_variable) ||
        !reaches(Place{copy.dstBinding, copy.dstArrayElement}, copy.descriptorCount, variable))
        return false;
    const uint32_t from = source.index_of(copy.srcBinding);
    const uint32_t to = index_of(copy.dstBinding);
    if (!takes(to, source.bindings_.at(from).type_) && !source.takes(from, bindings_.at(to).type_)) return false;
    return bindings_.at(to).type_ != VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK ||
           four_aligned(copy.srcArrayElement, copy.dstArrayElement, copy.descriptorCount);
}

bool VulkanSetLayout::admits(const VkDescriptorUpdateTemplateEntry &entry, uint32_t variable) const
{
    AV_SCOPE("VulkanSetLayout::admits");
    const VkDescriptorType type = entry.descriptorType;
    if (type == VK_DESCRIPTOR_TYPE_MUTABLE_EXT || type_bit(type) == 0u) return false;
    if (!reaches(Place{entry.dstBinding, entry.dstArrayElement}, entry.descriptorCount, variable) ||
        !takes(index_of(entry.dstBinding), type))
        return false;
    return type != VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK ||
           four_aligned(entry.dstArrayElement, entry.descriptorCount, 0u);
}

bool VulkanSetLayout::settle(Place &at, uint32_t variable) const
{
    AV_SCOPE("VulkanSetLayout::settle");
    uint32_t index = index_of(at.binding_);
    while (index < bindings_.size() && at.element_ >= count_of(index, variable)) {
        at.element_ -= count_of(index, variable);
        index++;
    }
    if (index == bindings_.size()) return false;
    at.binding_ = bindings_.at(index).binding_;
    return true;
}

bool VulkanSetLayout::next(Place &at, uint32_t variable) const
{
    AV_SCOPE("VulkanSetLayout::next");
    at.element_++;
    return settle(at, variable);
}

bool VulkanSetLayout::fixes(uint32_t binding) const
{
    AV_SCOPE("VulkanSetLayout::fixes");
    const uint32_t index = index_of(binding);
    return index != bindings_.size() && bindings_.at(index).immutable_;
}

bool VulkanSetLayout::holds(uint32_t binding) const
{
    AV_SCOPE("VulkanSetLayout::holds");
    return index_of(binding) != bindings_.size();
}

bool VulkanSetLayout::holds_handles(uint32_t binding) const
{
    AV_SCOPE("VulkanSetLayout::holds_handles");
    const uint32_t index = index_of(binding);
    return index != bindings_.size() && (type_bit(bindings_.at(index).type_) & handleless_bits) == 0u;
}

bool VulkanSetLayout::matches(const VulkanSetLayout &other) const
{
    AV_SCOPE("VulkanSetLayout::matches");
    if (&other == this) return true;
    if (other.pushed_ != pushed_ || other.bindings_.size() != bindings_.size()) return false;
    for (uint32_t index = 0u; index < bindings_.size(); index++) {
        const Binding &mine = bindings_.at(index);
        const Binding &theirs = other.bindings_.at(index);
        if (mine.binding_ != theirs.binding_ || mine.count_ != theirs.count_ || mine.type_ != theirs.type_ ||
            mine.stages_ != theirs.stages_ || mine.flags_ != theirs.flags_ || mine.mutable_ != theirs.mutable_ ||
            mine.immutable_ != theirs.immutable_)
            return false;
    }
    return true;
}

bool VulkanSetLayout::pushed() const
{
    AV_SCOPE("VulkanSetLayout::pushed");
    return pushed_;
}

bool VulkanSetLayout::varies() const
{
    AV_SCOPE("VulkanSetLayout::varies");
    return bindings_.size() != 0u &&
           (bindings_.at(bindings_.size() - 1u).flags_ & VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT) != 0u;
}

uint32_t VulkanSetLayout::most_variable() const
{
    AV_SCOPE("VulkanSetLayout::most_variable");
    return varies() ? bindings_.at(bindings_.size() - 1u).count_ : 0u;
}

bool VulkanSetLayout::variable_binding(uint32_t &binding) const
{
    AV_SCOPE("VulkanSetLayout::variable_binding");
    if (!varies()) return false;
    binding = bindings_.at(bindings_.size() - 1u).binding_;
    return true;
}

// The bytes a set of this layout takes in a descriptor buffer, not counting a variable-count binding: the spec bounds
// only the bindings without a variable count by the buffer, and such a binding always comes last.
void VulkanSetLayout::occupy(uint64_t bytes)
{
    AV_SCOPE("VulkanSetLayout::occupy");
    footprint_ = bytes;
    buffered_ = true;
}

bool VulkanSetLayout::footprint(uint64_t &bytes) const
{
    AV_SCOPE("VulkanSetLayout::footprint");
    bytes = footprint_;
    return buffered_;
}

uint64_t VulkanSetLayout::descriptors_of(VkDescriptorType type) const
{
    AV_SCOPE("VulkanSetLayout::descriptors_of");
    uint64_t total = 0u;
    for (uint32_t index = 0u; index < bindings_.size(); index++)
        if (bindings_.at(index).type_ == type) total += bindings_.at(index).count_;
    return total;
}

uint32_t VulkanSetLayout::dynamics() const
{
    AV_SCOPE("VulkanSetLayout::dynamics");
    uint32_t total = 0u;
    for (uint32_t index = 0u; index < bindings_.size(); index++)
        if ((type_bit(bindings_.at(index).type_) & dynamic_bits) != 0u) total += bindings_.at(index).count_;
    return total;
}

// Dynamic offsets are consumed in binding order and then element order, so a dynamic descriptor's slot counts the
// dynamic descriptors of every lower binding.
bool VulkanSetLayout::dynamic_slot(const Place &at, uint32_t &slot) const
{
    AV_SCOPE("VulkanSetLayout::dynamic_slot");
    slot = 0u;
    for (uint32_t index = 0u; index < bindings_.size(); index++) {
        const Binding &named = bindings_.at(index);
        const bool     dynamic = (type_bit(named.type_) & dynamic_bits) != 0u;
        if (named.binding_ == at.binding_) {
            slot += at.element_;
            return dynamic && at.element_ < named.count_;
        }
        if (dynamic) slot += named.count_;
    }
    return false;
}

uint64_t VulkanSetLayout::device() const
{
    AV_SCOPE("VulkanSetLayout::device");
    return device_;
}

void VulkanSetLayout::retain()
{
    AV_SCOPE("VulkanSetLayout::retain");
    users_++;
}

bool VulkanSetLayout::release()
{
    AV_SCOPE("VulkanSetLayout::release");
    if (users_ != 0u) users_--;
    return users_ == 0u;
}

uint32_t VulkanSetLayout::users() const
{
    AV_SCOPE("VulkanSetLayout::users");
    return users_;
}

bool VulkanSetLayout::invariants_hold() const
{
    AV_SCOPE("VulkanSetLayout::invariants_hold");
    if (!bindings_.invariants_hold()) return false;
    for (uint32_t index = 0u; index < bindings_.size(); index++) {
        const Binding &named = bindings_.at(index);
        if (index != 0u && named.binding_ <= bindings_.at(index - 1u).binding_) return false;
        if (type_bit(named.type_) == 0u) return false;
        if ((named.type_ == VK_DESCRIPTOR_TYPE_MUTABLE_EXT) != (named.mutable_ != 0u)) return false;
        if (index + 1u < bindings_.size() && (named.flags_ & VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT) != 0u)
            return false;
    }
    return true;
}

}
