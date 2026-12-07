#include "executor/vulkan/vulkan_set_layouts.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

VulkanSetLayouts::VulkanSetLayouts(BlockSource &blocks)
    : blocks_(blocks), pool_(blocks), pipeline_pool_(blocks), uses_(blocks, Pool::paged),
      pipelines_(blocks, Pool::paged)
{
    AV_SCOPE("VulkanSetLayouts::VulkanSetLayouts");
}

VulkanSetLayouts::Pipeline::Pipeline(BlockSource &blocks, uint64_t device) : sets_(blocks, Pool::paged), device_(device)
{
    AV_SCOPE("VulkanSetLayouts::Pipeline::Pipeline");
}

Status VulkanSetLayouts::prepare(uint64_t device, const VkDescriptorSetLayoutCreateInfo &create,
                                 VulkanSetLayout *&layout)
{
    AV_SCOPE("VulkanSetLayouts::prepare");
    layout = nullptr;
    if (pool_.create(layout, blocks_, device) != Status::ok) return Status::no_memory;
    const Status taken = layout->take(create);
    if (taken == Status::ok) return taken;
    discard(layout);
    layout = nullptr;
    return taken;
}

void VulkanSetLayouts::discard(VulkanSetLayout *layout)
{
    AV_SCOPE("VulkanSetLayouts::discard");
    if (layout != nullptr && layout->users() == 0u) static_cast<void>(pool_.destroy(layout));
}

Status VulkanSetLayouts::use(uint64_t made, const VulkanSetLayout &layout, uint32_t variable, Role role)
{
    AV_SCOPE("VulkanSetLayouts::use");
    // Every record a caller can name came out of pool_, so it is this table's to count.
    auto *const named = const_cast<VulkanSetLayout *>(&layout);
    named->retain();
    if (made != 0u) forget(made);
    uint32_t     slot = 0u;
    const Status inserted =
        made != 0u ? uses_.insert(made, Use{named, variable, role}, slot) : Status::invalid_parameter;
    if (inserted != Status::ok) let_go(named);
    return inserted;
}

Status VulkanSetLayouts::take_layout(uint64_t made, VulkanSetLayout *layout)
{
    AV_SCOPE("VulkanSetLayouts::take_layout");
    if (layout == nullptr) return Status::invalid_parameter;
    return use(made, *layout, layout->most_variable(), Role::layout);
}

Status VulkanSetLayouts::take_pipeline(uint64_t made, uint64_t device, const VkDescriptorSetLayout *layouts,
                                       uint32_t count)
{
    AV_SCOPE("VulkanSetLayouts::take_pipeline");
    if (made == 0u || (layouts == nullptr && count != 0u)) return Status::invalid_parameter;
    forget(made);
    Pipeline *pipeline = nullptr;
    if (pipeline_pool_.create(pipeline, blocks_, device) != Status::ok) return Status::no_memory;
    Status kept = pipeline->sets_.reserve(count);
    for (uint32_t index = 0u; index < count && kept == Status::ok; index++) {
        uint32_t               variable = 0u;
        const VulkanSetLayout *named = used(reinterpret_cast<uint64_t>(layouts[index]), Role::layout, variable);
        auto *const            held = const_cast<VulkanSetLayout *>(named);
        kept = pipeline->sets_.append(held);
        if (kept == Status::ok && held != nullptr) held->retain();
    }
    uint32_t slot = 0u;
    if (kept == Status::ok) kept = pipelines_.insert(made, pipeline, slot);
    if (kept != Status::ok) let_go(pipeline);
    return kept;
}

Status VulkanSetLayouts::make_room(uint32_t uses)
{
    AV_SCOPE("VulkanSetLayouts::make_room");
    if (uses > KeyedSlots<uint64_t, Use>::most_entries - uses_.count()) return Status::no_memory;
    return uses_.reserve(uses_.count() + uses);
}

Status VulkanSetLayouts::take_set(uint64_t set, const VulkanSetLayout &layout, uint32_t variable)
{
    AV_SCOPE("VulkanSetLayouts::take_set");
    return use(set, layout, variable, Role::set);
}

Status VulkanSetLayouts::take_template(uint64_t made, const VulkanSetLayout &layout)
{
    AV_SCOPE("VulkanSetLayouts::take_template");
    return use(made, layout, layout.most_variable(), Role::update_template);
}

void VulkanSetLayouts::let_go(VulkanSetLayout *layout)
{
    AV_SCOPE("VulkanSetLayouts::let_go");
    if (layout != nullptr && layout->release()) static_cast<void>(pool_.destroy(layout));
}

void VulkanSetLayouts::let_go(Pipeline *pipeline)
{
    AV_SCOPE("VulkanSetLayouts::let_go");
    for (uint32_t index = 0u; index < pipeline->sets_.size(); index++) let_go(pipeline->sets_.at(index));
    static_cast<void>(pipeline_pool_.destroy(pipeline));
}

void VulkanSetLayouts::forget(uint64_t made)
{
    AV_SCOPE("VulkanSetLayouts::forget");
    Use held = {};
    if (uses_.take(made, held)) let_go(held.layout_);
    Pipeline *pipeline = nullptr;
    if (pipelines_.take(made, pipeline)) let_go(pipeline);
}

void VulkanSetLayouts::forget_device(uint64_t device)
{
    AV_SCOPE("VulkanSetLayouts::forget_device");
    uses_.erase_if([&](uint64_t, Use &held) {
        if (held.layout_->device() != device) return false;
        let_go(held.layout_);
        return true;
    });
    pipelines_.erase_if([&](uint64_t, Pipeline *&pipeline) {
        if (pipeline->device_ != device) return false;
        let_go(pipeline);
        return true;
    });
}

void VulkanSetLayouts::clear()
{
    AV_SCOPE("VulkanSetLayouts::clear");
    uses_.clear();
    pipelines_.clear();
    pipeline_pool_.destroy_all();
    pool_.destroy_all();
}

const VulkanSetLayout *VulkanSetLayouts::used(uint64_t made, Role role, uint32_t &variable) const
{
    AV_SCOPE("VulkanSetLayouts::used");
    variable = 0u;
    const Use *const found = made != 0u ? uses_.find(made) : nullptr;
    if (found == nullptr || found->role_ != role) return nullptr;
    variable = found->variable_;
    return found->layout_;
}

const VulkanSetLayout *VulkanSetLayouts::layout(uint64_t made) const
{
    AV_SCOPE("VulkanSetLayouts::layout");
    uint32_t variable = 0u;
    return used(made, Role::layout, variable);
}

const VulkanSetLayout *VulkanSetLayouts::of_set(uint64_t set, uint32_t &variable) const
{
    AV_SCOPE("VulkanSetLayouts::of_set");
    return used(set, Role::set, variable);
}

const VulkanSetLayout *VulkanSetLayouts::of_template(uint64_t made) const
{
    AV_SCOPE("VulkanSetLayouts::of_template");
    uint32_t variable = 0u;
    return used(made, Role::update_template, variable);
}

const VulkanSetLayout *VulkanSetLayouts::of_pipeline(uint64_t pipeline, uint32_t set) const
{
    AV_SCOPE("VulkanSetLayouts::of_pipeline");
    Pipeline *const *const found = pipelines_.find(pipeline);
    if (found == nullptr || set >= (*found)->sets_.size()) return nullptr;
    return (*found)->sets_.at(set);
}

uint32_t VulkanSetLayouts::sets_of(uint64_t pipeline) const
{
    AV_SCOPE("VulkanSetLayouts::sets_of");
    Pipeline *const *const found = pipelines_.find(pipeline);
    return found != nullptr ? (*found)->sets_.size() : 0u;
}

bool VulkanSetLayouts::binds(uint64_t pipeline, uint32_t first, const VkDescriptorSet *sets, uint32_t count,
                             uint32_t offsets) const
{
    AV_SCOPE("VulkanSetLayouts::binds");
    Pipeline *const *const found = pipelines_.find(pipeline);
    if (found == nullptr || (count != 0u && sets == nullptr)) return false;
    const uint32_t held = (*found)->sets_.size();
    if (first > held || count > held - first) return false;
    uint64_t dynamics = 0u;
    for (uint32_t at = 0u; at < count; at++)
        if (!bound((*found)->sets_.at(first + at), sets[at], dynamics)) return false;
    return dynamics == offsets;
}

bool VulkanSetLayouts::binds(const VkPipelineLayoutCreateInfo &create, uint32_t first, const VkDescriptorSet *sets,
                             uint32_t count, uint32_t offsets) const
{
    AV_SCOPE("VulkanSetLayouts::binds");
    if (first > create.setLayoutCount || count > create.setLayoutCount - first) return false;
    if (count != 0u && (sets == nullptr || create.pSetLayouts == nullptr)) return false;
    uint64_t dynamics = 0u;
    for (uint32_t at = 0u; at < count; at++) {
        uint32_t variable = 0u;
        const VulkanSetLayout *const expected =
            used(reinterpret_cast<uint64_t>(create.pSetLayouts[first + at]), Role::layout, variable);
        if (!bound(expected, sets[at], dynamics)) return false;
    }
    return dynamics == offsets;
}

bool VulkanSetLayouts::bound(const VulkanSetLayout *expected, VkDescriptorSet set, uint64_t &dynamics) const
{
    AV_SCOPE("VulkanSetLayouts::bound");
    if (set == VK_NULL_HANDLE) return true;
    uint32_t                     variable = 0u;
    const VulkanSetLayout *const held = used(reinterpret_cast<uint64_t>(set), Role::set, variable);
    if (held == nullptr || expected == nullptr || !held->matches(*expected)) return false;
    dynamics += held->descriptors_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) +
                held->descriptors_of(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC);
    return true;
}

bool VulkanSetLayouts::dynamic_totals(const VkPipelineLayoutCreateInfo &create, uint64_t &uniforms,
                                      uint64_t &storage) const
{
    AV_SCOPE("VulkanSetLayouts::dynamic_totals");
    uniforms = 0u;
    storage = 0u;
    if (create.setLayoutCount != 0u && create.pSetLayouts == nullptr) return false;
    for (uint32_t at = 0u; at < create.setLayoutCount; at++) {
        if (create.pSetLayouts[at] == VK_NULL_HANDLE) continue;
        uint32_t                     variable = 0u;
        const VulkanSetLayout *const named =
            used(reinterpret_cast<uint64_t>(create.pSetLayouts[at]), Role::layout, variable);
        if (named == nullptr) return false;
        uniforms += named->descriptors_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC);
        storage += named->descriptors_of(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC);
    }
    return true;
}

uint32_t VulkanSetLayouts::count() const
{
    AV_SCOPE("VulkanSetLayouts::count");
    return uses_.count() + pipelines_.count();
}

uint32_t VulkanSetLayouts::layouts() const
{
    AV_SCOPE("VulkanSetLayouts::layouts");
    return pool_.live();
}

bool VulkanSetLayouts::invariants_hold() const
{
    AV_SCOPE("VulkanSetLayouts::invariants_hold");
    if (!pool_.invariants_hold() || !pipeline_pool_.invariants_hold() || !uses_.invariants_hold() ||
        !pipelines_.invariants_hold() || pipeline_pool_.live() != pipelines_.count())
        return false;
    bool sound = true;
    uses_.for_each([&sound](uint64_t, const Use &held) {
        sound = sound && held.layout_ != nullptr && held.layout_->users() != 0u && held.layout_->invariants_hold();
    });
    pipelines_.for_each([&sound](uint64_t, Pipeline *const &pipeline) {
        sound = sound && pipeline != nullptr && pipeline->sets_.invariants_hold();
        for (uint32_t index = 0u; sound && index < pipeline->sets_.size(); index++)
            sound = pipeline->sets_.at(index) == nullptr || pipeline->sets_.at(index)->users() != 0u;
    });
    return sound;
}

}
