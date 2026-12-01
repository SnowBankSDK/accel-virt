#ifndef AV_VULKAN_PROGRESS_HPP
#define AV_VULKAN_PROGRESS_HPP

#include "core/trace/function_scope.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class TeardownBudget;

class VulkanProgress {
public:
    virtual uint64_t marked() const = 0;
    virtual uint64_t reached(uint64_t device) = 0;
    virtual uint64_t reserve(uint64_t device) = 0;
    virtual void     commit(uint64_t mark, uint64_t queue) = 0;
    virtual void     cancel(uint64_t mark) = 0;
    virtual bool     wait_idle(uint64_t device) = 0;
    virtual bool     wait_marks(uint64_t device, const uint64_t *marks, uint32_t count) = 0;
    virtual bool     drain(uint64_t device, TeardownBudget &budget) = 0;
    virtual void     begin_poll() = 0;
    virtual bool     lost() const = 0;
    virtual bool     timeline(uint64_t, uint64_t, VkSemaphore &, uint64_t &)
    {
        AV_SCOPE("VulkanProgress::timeline");
        return false;
    }
    virtual bool     timelined(uint64_t) const
    {
        AV_SCOPE("VulkanProgress::timelined");
        return false;
    }
    virtual void     commit_timeline(uint64_t mark, uint64_t queue, uint64_t)
    {
        AV_SCOPE("VulkanProgress::commit_timeline");
        commit(mark, queue);
    }

protected:
    VulkanProgress() = default;
    ~VulkanProgress() = default;
};

}

#endif
