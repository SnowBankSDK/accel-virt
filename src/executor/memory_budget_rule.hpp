#ifndef AV_MEMORY_BUDGET_RULE_HPP
#define AV_MEMORY_BUDGET_RULE_HPP

#include "proto/submission/lease_record.hpp"

#include <stdint.h>

#include <vulkan/vulkan_core.h>

namespace av {

class MemoryBudgetRule {
public:
    enum class Pool : uint32_t { system = 1u, video = 2u };

    MemoryBudgetRule();

    void              learn(const VkPhysicalDeviceMemoryProperties &gpu);
    bool              knows(uint32_t type) const;
    LeaseRecord::Kind budget(uint32_t type, Pool pool) const;
    LeaseRecord::Kind heap_budget(uint32_t heap, Pool pool) const;
    uint64_t          video_bytes() const;

private:
    bool device_local_heap(uint32_t heap) const;

    VkPhysicalDeviceMemoryProperties gpu_;
    bool                             system_heap_;
};

}

#endif
