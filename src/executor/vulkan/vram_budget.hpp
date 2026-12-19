#ifndef AV_VRAM_BUDGET_HPP
#define AV_VRAM_BUDGET_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"
#include "executor/memory_budget_rule.hpp"
#include "executor/vram_account.hpp"

#include <stdint.h>

#include <vulkan/vulkan.h>

namespace av {

class BlockSource;
class ByteLedger;
class SessionLease;

class VramBudget {
public:
    // The pool of memory an application maps on a GPU whose video memory is the host's RAM: no heap of the device.
    static constexpr uint32_t staging_pool = VK_MAX_MEMORY_HEAPS;

    explicit VramBudget(BlockSource &blocks);
    VramBudget(const VramBudget &) = delete;
    VramBudget &operator=(const VramBudget &) = delete;

    void     bind(ByteLedger *vram, ByteLedger *host);
    void     reserve_from(SessionLease *lease);
    void     learn(const VkPhysicalDeviceMemoryProperties &host);
    uint32_t pool_of(uint32_t heap, uint32_t host_type) const;
    void     clamp(VkPhysicalDeviceMemoryProperties &answer) const;
    void     clamp(VkPhysicalDeviceProperties2 &answer) const;
    void     report(VkPhysicalDeviceMemoryBudgetPropertiesEXT &budget) const;
    [[nodiscard]] bool admit(uint32_t heap, uint64_t size);
    void     refund(uint32_t heap, uint64_t size);
    bool     system(uint32_t heap) const;
    [[nodiscard]] Status commit(uint32_t heap, uint64_t memory, uint64_t size);
    void     release(uint64_t memory);
    void     close();
    void     write_off();
    uint64_t used(uint32_t heap) const;
    uint64_t held() const;
    uint64_t host_held() const;

    bool invariants_hold() const;

private:
    struct Allocation {
        uint64_t size_;
        uint32_t heap_;
    };

    bool capped(uint32_t heap) const;

    VkPhysicalDeviceMemoryProperties host_;
    MemoryBudgetRule                 rule_;
    VramAccount                      account_;
    VramAccount                      host_account_;
    uint64_t                         used_[VK_MAX_MEMORY_HEAPS];
    KeyedSlots<uint64_t, Allocation> allocations_;
};

}

#endif
