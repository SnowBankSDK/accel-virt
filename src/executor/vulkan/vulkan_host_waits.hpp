#ifndef AV_VULKAN_HOST_WAITS_HPP
#define AV_VULKAN_HOST_WAITS_HPP

#include "core/support/growable_array.hpp"
#include "core/support/status.hpp"
#include "core/trace/function_scope.hpp"

#include <stdint.h>

namespace av {

class BlockSource;

class VulkanHostWaits {
public:
    explicit VulkanHostWaits(BlockSource &blocks);
    VulkanHostWaits(const VulkanHostWaits &) = delete;
    VulkanHostWaits &operator=(const VulkanHostWaits &) = delete;

    [[nodiscard]] Status record(uint64_t buffer, uint64_t event);
    [[nodiscard]] Status record_set(uint64_t buffer, uint64_t event);
    [[nodiscard]] Status inherit(uint64_t primary, uint64_t secondary);
    void                 forget_set(uint64_t buffer, uint64_t event);
    void                 forget_buffer(uint64_t buffer);
    void                 forget_event(uint64_t event);
    void                 clear();

    template <typename Visitor>
    void each(uint64_t buffer, Visitor visit) const
    {
        AV_SCOPE("VulkanHostWaits::each");
        for (const Wait &wait : waits_)
            if (wait.buffer_ == buffer && wait.role_ == Role::wait) visit(wait.event_);
    }

    template <typename Visitor>
    void each_waiter(uint64_t event, Visitor visit) const
    {
        AV_SCOPE("VulkanHostWaits::each_waiter");
        for (const Wait &wait : waits_)
            if (wait.event_ == event && wait.role_ == Role::wait) visit(wait.buffer_);
    }

    bool     waits(uint64_t buffer, uint64_t event) const;
    bool     sets(uint64_t buffer, uint64_t event) const;
    bool     any() const;
    uint32_t count() const;

    bool invariants_hold() const;

private:
    enum class Role : uint8_t { wait, set };

    struct Wait {
        uint64_t buffer_;
        uint64_t event_;
        Role     role_;
    };

    bool     holds(uint64_t buffer, uint64_t event, Role role) const;
    void     remove(uint32_t index);

    GrowableArray<Wait> waits_;
    uint32_t            waiting_;
};

}

#endif
