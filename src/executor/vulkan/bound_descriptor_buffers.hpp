#ifndef AV_BOUND_DESCRIPTOR_BUFFERS_HPP
#define AV_BOUND_DESCRIPTOR_BUFFERS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

// The descriptor buffers each recording command buffer has bound: a set's offset only means something against the
// buffer bound at its index, so this is what an offset is judged by.
class BoundDescriptorBuffers {
public:
    static constexpr uint32_t most_bindings = 32u;

    explicit BoundDescriptorBuffers(BlockSource &blocks);
    BoundDescriptorBuffers(const BoundDescriptorBuffers &) = delete;
    BoundDescriptorBuffers &operator=(const BoundDescriptorBuffers &) = delete;

    [[nodiscard]] Status bind(uint64_t buffer, const VkDescriptorBufferBindingInfoEXT *infos, uint32_t count);
    bool                 binding(uint64_t buffer, uint32_t index, uint64_t &address, VkBufferUsageFlags2 &usage) const;
    void                 forget(uint64_t buffer);
    void                 clear();
    uint32_t             count() const;
    bool                 invariants_hold() const;

private:
    struct Bound {
        uint32_t            count_;
        uint64_t            addresses_[most_bindings];
        VkBufferUsageFlags2 usages_[most_bindings];
    };

    KeyedSlots<uint64_t, Bound> buffers_;
};

}

#endif
