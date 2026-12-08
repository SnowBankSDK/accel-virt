#include "executor/vulkan/bound_pipelines.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr VkShaderStageFlags graphics_stages =
    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT |
    VK_SHADER_STAGE_GEOMETRY_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT;
constexpr VkShaderStageFlags mesh_stages = VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT;
constexpr VkShaderStageFlags ray_stages = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                                          VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                                          VK_SHADER_STAGE_INTERSECTION_BIT_KHR | VK_SHADER_STAGE_CALLABLE_BIT_KHR;

}

BoundPipelines::BoundPipelines(BlockSource &blocks) : recordings_(blocks, Pool::paged)
{
    AV_SCOPE("BoundPipelines::BoundPipelines");
}

Status BoundPipelines::held(uint64_t recording, Recording *&known)
{
    AV_SCOPE("BoundPipelines::held");
    known = recordings_.find(recording);
    if (known != nullptr) return Status::ok;
    uint32_t     slot = 0u;
    const Status kept = recordings_.insert(recording, Recording{0u, 0u, false, false}, slot);
    if (kept == Status::ok) known = recordings_.find(recording);
    return kept;
}

// A pipeline bound at the graphics point unbinds every graphics shader object, and a compute pipeline always runs a
// compute shader.
Status BoundPipelines::bind(uint64_t recording, VkPipelineBindPoint point, VkShaderStageFlags stages)
{
    AV_SCOPE("BoundPipelines::bind");
    if (point != VK_PIPELINE_BIND_POINT_GRAPHICS && point != VK_PIPELINE_BIND_POINT_COMPUTE &&
        point != VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR)
        return Status::invalid_parameter;
    Recording   *known = nullptr;
    const Status kept = held(recording, known);
    if (kept != Status::ok) return kept;
    if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) {
        known->graphics_ = stages & graphics_stages;
        known->piped_ = true;
    } else if (point == VK_PIPELINE_BIND_POINT_COMPUTE) {
        known->compute_ = VK_SHADER_STAGE_COMPUTE_BIT;
    } else {
        known->traced_ = true;
    }
    return Status::ok;
}

// A shader object bound at a graphics stage unbinds the graphics pipeline, so the graphics point then holds only the
// shader objects bound since; a null shader unbinds its stage.
Status BoundPipelines::bind_shader(uint64_t recording, VkShaderStageFlagBits stage, uint64_t shader)
{
    AV_SCOPE("BoundPipelines::bind_shader");
    const VkShaderStageFlags bit = stage;
    if (bit != VK_SHADER_STAGE_COMPUTE_BIT && ((bit & graphics_stages) != bit || (bit & (bit - 1u)) != 0u || bit == 0u))
        return Status::invalid_parameter;
    Recording   *known = nullptr;
    const Status kept = held(recording, known);
    if (kept != Status::ok) return kept;
    if (bit == VK_SHADER_STAGE_COMPUTE_BIT) {
        known->compute_ = shader != 0u ? bit : 0u;
        return Status::ok;
    }
    if (known->piped_) {
        known->graphics_ = 0u;
        known->piped_ = false;
    }
    known->graphics_ = shader != 0u ? known->graphics_ | bit : known->graphics_ & ~bit;
    return Status::ok;
}

// A draw runs a vertex stage and no mesh stage, a mesh draw a mesh stage and no vertex stage
// (VUID-vkCmdDraw-stage-06481, VUID-vkCmdDrawMeshTasksEXT-stage-06480 and the None-08606 rule of every action).
bool BoundPipelines::admits(uint64_t recording, Action action) const
{
    AV_SCOPE("BoundPipelines::admits");
    const Recording *const known = recordings_.find(recording);
    if (known == nullptr) return false;
    switch (action) {
    case Action::draw:
        return (known->graphics_ & VK_SHADER_STAGE_VERTEX_BIT) != 0u && (known->graphics_ & mesh_stages) == 0u;
    case Action::mesh_draw:
        return (known->graphics_ & VK_SHADER_STAGE_MESH_BIT_EXT) != 0u &&
               (known->graphics_ & VK_SHADER_STAGE_VERTEX_BIT) == 0u;
    case Action::dispatch: return known->compute_ != 0u;
    case Action::trace: return known->traced_;
    }
    return false;
}

// Generated commands run the shaders of every bind point their stages name.
bool BoundPipelines::runs(uint64_t recording, VkShaderStageFlags stages) const
{
    AV_SCOPE("BoundPipelines::runs");
    if (stages == 0u) return false;
    if ((stages & VK_SHADER_STAGE_COMPUTE_BIT) != 0u && !admits(recording, Action::dispatch)) return false;
    if ((stages & ray_stages) != 0u && !admits(recording, Action::trace)) return false;
    if ((stages & graphics_stages) == 0u) return true;
    return admits(recording, (stages & VK_SHADER_STAGE_MESH_BIT_EXT) != 0u ? Action::mesh_draw : Action::draw);
}

void BoundPipelines::forget(uint64_t recording)
{
    AV_SCOPE("BoundPipelines::forget");
    static_cast<void>(recordings_.erase(recording));
}

void BoundPipelines::clear()
{
    AV_SCOPE("BoundPipelines::clear");
    recordings_.clear();
}

uint32_t BoundPipelines::recordings() const
{
    AV_SCOPE("BoundPipelines::recordings");
    return recordings_.count();
}

bool BoundPipelines::invariants_hold() const
{
    AV_SCOPE("BoundPipelines::invariants_hold");
    bool sound = recordings_.invariants_hold();
    recordings_.for_each([&sound](uint64_t, const Recording &known) {
        sound = sound && (known.graphics_ & ~graphics_stages) == 0u &&
                (known.compute_ == 0u || known.compute_ == VK_SHADER_STAGE_COMPUTE_BIT);
    });
    return sound;
}

}
