#ifndef AV_BOUND_PIPELINES_HPP
#define AV_BOUND_PIPELINES_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

// The shaders each recording has bound at each bind point, by pipeline or by shader object. A driver runs an action
// with the shaders its bind point holds and reads them without looking (radv_dispatch, radv_before_draw,
// radv_emit_userdata_mesh, radv_trace_rays), so an action is admitted only where its bind point holds what it runs.
class BoundPipelines {
public:
    enum class Action : uint8_t { draw, mesh_draw, dispatch, trace };

    explicit BoundPipelines(BlockSource &blocks);
    BoundPipelines(const BoundPipelines &) = delete;
    BoundPipelines &operator=(const BoundPipelines &) = delete;

    [[nodiscard]] Status bind(uint64_t recording, VkPipelineBindPoint point, VkShaderStageFlags stages);
    [[nodiscard]] Status bind_shader(uint64_t recording, VkShaderStageFlagBits stage, uint64_t shader);
    bool                 admits(uint64_t recording, Action action) const;
    bool                 runs(uint64_t recording, VkShaderStageFlags stages) const;
    void                 forget(uint64_t recording);
    void                 clear();
    uint32_t             recordings() const;
    bool                 invariants_hold() const;

private:
    struct Recording {
        VkShaderStageFlags graphics_;
        VkShaderStageFlags compute_;
        bool               piped_;
        bool               traced_;
    };

    Status held(uint64_t recording, Recording *&known);

    KeyedSlots<uint64_t, Recording> recordings_;
};

}

#endif
