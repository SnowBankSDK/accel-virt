#ifndef AV_PUSH_CONSTANT_LAYOUTS_HPP
#define AV_PUSH_CONSTANT_LAYOUTS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

class PushConstantLayouts {
public:
    static constexpr uint32_t most_ranges = 32u;

    explicit PushConstantLayouts(BlockSource &blocks);
    PushConstantLayouts(const PushConstantLayouts &) = delete;
    PushConstantLayouts &operator=(const PushConstantLayouts &) = delete;

    void                 limit(uint32_t bytes);
    bool                 fits(const VkPushConstantRange *ranges, uint32_t count) const;
    [[nodiscard]] Status take(uint64_t layout, uint64_t device, const VkPushConstantRange *ranges, uint32_t count);
    void                 forget(uint64_t layout);
    void                 forget_device(uint64_t device);
    bool                 admits(uint64_t layout, VkShaderStageFlags stages, uint32_t offset, uint32_t size) const;
    uint32_t             count() const;
    bool                 invariants_hold() const;

private:
    struct Layout {
        bool covers(VkShaderStageFlags stage, uint64_t begin, uint64_t end) const;

        uint64_t            device_;
        uint32_t            count_;
        VkPushConstantRange ranges_[most_ranges];
    };

    KeyedSlots<uint64_t, Layout> layouts_;
    uint32_t                     limit_;
};

}

#endif
