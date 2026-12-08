#ifndef AV_DYNAMIC_BUFFER_RANGES_HPP
#define AV_DYNAMIC_BUFFER_RANGES_HPP

#include "core/support/growable_array.hpp"
#include "core/support/keyed_slots.hpp"
#include "core/support/object_pool.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;
class VulkanAddresses;
class VulkanSetLayouts;

// The buffer, offset and range each dynamic buffer descriptor of a set was last written with. A bind adds its dynamic
// offset to the descriptor's offset and the driver reads the range from there, so a bind is judged against what the
// set holds when it is bound; dynamic descriptors cannot be updated after bind, so the set cannot change under it.
class DynamicBufferRanges {
public:
    DynamicBufferRanges(BlockSource &blocks, const VulkanAddresses &buffers, const VulkanSetLayouts &layouts);
    DynamicBufferRanges(const DynamicBufferRanges &) = delete;
    DynamicBufferRanges &operator=(const DynamicBufferRanges &) = delete;

    [[nodiscard]] Status take(uint64_t set, uint64_t device);
    void                 forget(uint64_t set);
    void                 forget_device(uint64_t device);
    void                 clear();

    void                 written(const VkWriteDescriptorSet *writes, uint32_t count);
    void                 copied(const VkCopyDescriptorSet *copies, uint32_t count);
    [[nodiscard]] Status stage(uint64_t set, uint32_t binding, uint32_t element, uint64_t buffer, uint64_t offset,
                               uint64_t range);
    void                 commit();
    void                 drop();

    bool bound(const VkDescriptorSet *sets, uint32_t count, const uint32_t *offsets, uint32_t offset_count) const;

    uint32_t sets() const;
    uint32_t staged() const;
    bool     invariants_hold() const;

private:
    struct Range {
        uint64_t buffer_;
        uint64_t offset_;
        uint64_t range_;
    };

    struct Set {
        Set(BlockSource &blocks, uint64_t device);

        GrowableArray<Range> ranges_;
        uint64_t             device_;
    };

    struct Staged {
        uint64_t set_;
        uint32_t slot_;
        Range    range_;
    };

    Range *slot_of(uint64_t set, uint32_t binding, uint32_t element, uint32_t &slot);
    bool   fits(const Set &set, const uint32_t *offsets) const;

    const VulkanAddresses  &buffers_;
    const VulkanSetLayouts &layouts_;
    BlockSource            &blocks_;
    ObjectPool<Set>         pool_;
    KeyedSlots<uint64_t, Set *> sets_;
    GrowableArray<Staged>   staged_;
};

}

#endif
