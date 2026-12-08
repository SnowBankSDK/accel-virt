#ifndef AV_SHADER_GROUP_COUNTS_HPP
#define AV_SHADER_GROUP_COUNTS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

class ShaderGroupCounts {
public:
    explicit ShaderGroupCounts(BlockSource &blocks);
    ShaderGroupCounts(const ShaderGroupCounts &) = delete;
    ShaderGroupCounts &operator=(const ShaderGroupCounts &) = delete;

    void                 handle_size(uint32_t bytes);
    [[nodiscard]] Status take(uint64_t pipeline, uint64_t device, uint32_t groups, const VkPipeline *libraries,
                              uint32_t library_count);
    void                 forget(uint64_t pipeline);
    void                 forget_device(uint64_t device);
    bool                 admits(uint64_t pipeline, uint32_t first, uint32_t count, uint64_t bytes) const;
    bool                 holds(uint64_t pipeline, uint32_t group) const;
    uint32_t             count() const;
    bool                 invariants_hold() const;

private:
    struct Groups {
        uint64_t device_;
        uint32_t groups_;
    };

    KeyedSlots<uint64_t, Groups> pipelines_;
    uint32_t                     handle_size_;
};

}

#endif
