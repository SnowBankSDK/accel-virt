#ifndef AV_EXECUTOR_ROOT_PROBE_HPP
#define AV_EXECUTOR_ROOT_PROBE_HPP

#include "executor/executor_root.hpp"

#include <stdint.h>

namespace av {

class ContextSession;
class HostGpuSet;
class SessionShares;

struct ExecutorRootProbe {
    explicit ExecutorRootProbe(ExecutorRoot &target);

    HostGpuSet &gpus();
    void        forget_host();
    ContextSession &session_at(uint32_t slot);
    SessionShares  &shares_at(uint32_t slot);
    VulkanBackend  &vulkan_of(const ContextSession &session);
    void            remember(uint32_t slot, uint32_t sub_api, uint32_t gpu);
    uint32_t        group_of(const ContextSession &session) const;
    uint32_t        group_refs(uint32_t group) const;
    void            hold_lock();
    void            drop_lock();
    void            settle();
    void            stop_watch();
    void            mark_closing(const ContextSession &session, bool closing);
    void            leak_lost_after(uint64_t nanoseconds);

    ExecutorRoot &root;
};

}

#endif
