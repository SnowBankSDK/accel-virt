#include "executor/vulkan/shader_group_counts.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

ShaderGroupCounts::ShaderGroupCounts(BlockSource &blocks) : pipelines_(blocks, Pool::paged), handle_size_(0u)
{
    AV_SCOPE("ShaderGroupCounts::ShaderGroupCounts");
}

void ShaderGroupCounts::handle_size(uint32_t bytes)
{
    AV_SCOPE("ShaderGroupCounts::handle_size");
    handle_size_ = bytes;
}

Status ShaderGroupCounts::take(uint64_t pipeline, uint64_t device, uint32_t groups, const VkPipeline *libraries,
                               uint32_t library_count)
{
    AV_SCOPE("ShaderGroupCounts::take");
    if (pipeline == 0u || (libraries == nullptr && library_count != 0u)) return Status::invalid_parameter;
    uint64_t total = groups;
    for (uint32_t at = 0u; at < library_count; at++) {
        const Groups *const library = pipelines_.find(reinterpret_cast<uint64_t>(libraries[at]));
        if (library == nullptr) return Status::invalid_parameter;
        total += library->groups_;
        if (total > UINT32_MAX) return Status::invalid_parameter;
    }
    const Groups kept{device, static_cast<uint32_t>(total)};
    Groups *const known = pipelines_.find(pipeline);
    if (known != nullptr) {
        *known = kept;
        return Status::ok;
    }
    uint32_t slot = 0u;
    return pipelines_.insert(pipeline, kept, slot);
}

void ShaderGroupCounts::forget(uint64_t pipeline)
{
    AV_SCOPE("ShaderGroupCounts::forget");
    static_cast<void>(pipelines_.erase(pipeline));
}

void ShaderGroupCounts::forget_device(uint64_t device)
{
    AV_SCOPE("ShaderGroupCounts::forget_device");
    pipelines_.erase_if([device](uint64_t, Groups &groups) { return groups.device_ == device; });
}

bool ShaderGroupCounts::admits(uint64_t pipeline, uint32_t first, uint32_t count, uint64_t bytes) const
{
    AV_SCOPE("ShaderGroupCounts::admits");
    const Groups *const known = pipelines_.find(pipeline);
    return known != nullptr && handle_size_ != 0u && bytes != 0u && first < known->groups_ &&
           uint64_t{first} + count <= known->groups_ && uint64_t{count} * handle_size_ <= bytes;
}

bool ShaderGroupCounts::holds(uint64_t pipeline, uint32_t group) const
{
    AV_SCOPE("ShaderGroupCounts::holds");
    const Groups *const known = pipelines_.find(pipeline);
    return known != nullptr && group < known->groups_;
}

uint32_t ShaderGroupCounts::count() const
{
    AV_SCOPE("ShaderGroupCounts::count");
    return pipelines_.count();
}

bool ShaderGroupCounts::invariants_hold() const
{
    AV_SCOPE("ShaderGroupCounts::invariants_hold");
    return pipelines_.invariants_hold();
}

}
