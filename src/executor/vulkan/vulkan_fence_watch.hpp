#ifndef AV_VULKAN_FENCE_WATCH_HPP
#define AV_VULKAN_FENCE_WATCH_HPP

#include "device/shim/posix_condition.hpp"
#include "device/shim/posix_lock.hpp"
#include "executor/wake_signal.hpp"

#include <pthread.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

namespace av {

class VulkanFenceWatch {
public:
    static constexpr uint32_t most_watches = 8u;
    static constexpr uint32_t most_fences = 16u;
    static constexpr uint64_t slice_ns = 5000000u;

    VulkanFenceWatch();
    ~VulkanFenceWatch();
    VulkanFenceWatch(const VulkanFenceWatch &) = delete;
    VulkanFenceWatch &operator=(const VulkanFenceWatch &) = delete;

    void               bind(void (*signal)(void *context), void *context);
    void               unbind();
    bool               bound() const;
    struct Target {
        VkSemaphore semaphore_;
        uint64_t    value_;
    };

    [[nodiscard]] bool arm(VkDevice device, const VkFence *fences, uint32_t count, VkBool32 wait_all,
                           const Target *targets = nullptr);
    void               settle();

    void run();

    uint32_t armed() const;
    uint64_t raised() const;

    bool invariants_hold() const;

    void forget(VkDevice device);

private:
    static constexpr uint32_t most_cancels = 4u;

    enum class Stage : uint8_t { idle, armed, waiting };

    struct Watch {
        VkDevice    device_;
        VkFence     fences_[most_fences];
        uint32_t    count_;
        VkBool32    all_;
        Target      targets_[most_fences];
        VkSemaphore cancel_;
        uint64_t    cancel_at_;
        bool        targeted_;
        Stage       stage_;
    };

    struct Cancel {
        VkDevice    device_;
        VkSemaphore semaphore_;
        uint64_t    next_;
    };

    Cancel  *cancel_for(VkDevice device);
    void     wait_timelines(Watch &watch);
    void     wait_out(Watch &watch);
    uint32_t first_at(Stage stage) const;
    uint32_t busy() const;
    bool     staffed();
    void     end_threads();
    bool     stopping() const;

    WakeSignal        signal_;
    mutable PosixLock lock_;
    PosixCondition    armed_;
    PosixCondition    ended_;
    Watch             watches_[most_watches];
    Cancel            cancels_[most_cancels];
    pthread_t         threads_[most_watches];
    uint32_t          thread_count_;
    bool              ending_;
    uint32_t          stopping_;
    uint64_t          raised_;
};

}

#endif
