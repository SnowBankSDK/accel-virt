#ifndef AV_SPECIALIZATION_ENTRIES_HPP
#define AV_SPECIALIZATION_ENTRIES_HPP

#include "core/support/keyed_slots.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

class SpecializationEntries {
public:
    explicit SpecializationEntries(BlockSource &blocks);
    SpecializationEntries(const SpecializationEntries &) = delete;
    SpecializationEntries &operator=(const SpecializationEntries &) = delete;

    bool admits(const VkSpecializationInfo *info);
    bool invariants_hold() const;

private:
    bool unique(const VkSpecializationMapEntry *entries, uint32_t count);

    KeyedSlots<uint32_t, uint8_t> seen_;
};

}

#endif
