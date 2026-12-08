#ifndef AV_VULKAN_QUERY_POOLS_HPP
#define AV_VULKAN_QUERY_POOLS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

class VulkanQueryPools {
public:
    explicit VulkanQueryPools(BlockSource &blocks);
    VulkanQueryPools(const VulkanQueryPools &) = delete;
    VulkanQueryPools &operator=(const VulkanQueryPools &) = delete;

    [[nodiscard]] Status take(uint64_t pool, uint64_t device, const VkQueryPoolCreateInfo &create);
    void                 forget(uint64_t pool);
    void                 forget_device(uint64_t device);
    bool                 covers(uint64_t pool, uint32_t first, uint32_t count) const;
    bool                 begins(uint64_t pool, uint32_t query, uint32_t views) const;
    bool                 stamps(uint64_t pool, uint32_t query, uint32_t views) const;
    bool                 describes(uint64_t pool, uint32_t first, uint32_t count, VkQueryType type) const;
    bool                 results_fit(uint64_t pool, uint32_t first, uint32_t count, uint64_t bytes, uint64_t stride,
                                     VkQueryResultFlags flags) const;
    uint32_t             count() const;
    bool                 invariants_hold() const;

private:
    struct Queries {
        uint64_t    device_;
        uint32_t    queries_;
        uint32_t    values_;
        VkQueryType type_;
    };

    const Queries *covering(uint64_t pool, uint32_t first, uint32_t count) const;

    KeyedSlots<uint64_t, Queries> pools_;
};

}

#endif
