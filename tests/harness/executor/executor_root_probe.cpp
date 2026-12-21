#include "harness/executor/executor_root_probe.hpp"

#include <time.h>

namespace av {

ExecutorRootProbe::ExecutorRootProbe(ExecutorRoot &target) : root(target) {}

HostGpuSet &ExecutorRootProbe::gpus() { return root.gpus_; }

void ExecutorRootProbe::forget_host() { root.apis_ = nullptr; }

ContextSession &ExecutorRootProbe::session_at(uint32_t slot) { return root.sessions_[slot].object(); }

SessionShares &ExecutorRootProbe::shares_at(uint32_t slot) { return root.shares_[slot]; }

VulkanBackend &ExecutorRootProbe::vulkan_of(const ContextSession &session)
{
    return root.vulkan_[root.slot_of(&session)].object();
}

void ExecutorRootProbe::remember(uint32_t slot, uint32_t sub_api, uint32_t gpu)
{
    root.apis_of_[slot] = sub_api;
    root.gpus_of_[slot] = gpu;
}

uint32_t ExecutorRootProbe::group_of(const ContextSession &session) const
{
    return root.group_of_[root.slot_of(&session)];
}

uint32_t ExecutorRootProbe::group_refs(uint32_t group) const { return root.group_refs_[group]; }

void ExecutorRootProbe::hold_lock() { root.lock_.acquire(); }

void ExecutorRootProbe::drop_lock() { root.lock_.release(); }

void ExecutorRootProbe::leak_lost_after(uint64_t nanoseconds) { root.lost_leak_after_ = nanoseconds; }

void ExecutorRootProbe::mark_closing(const ContextSession &session, bool closing)
{
    root.lock_.acquire();
    root.closing_[root.slot_of(&session)] = closing;
    root.wake_.broadcast();
    root.lock_.release();
}

void ExecutorRootProbe::stop_watch()
{
    root.stop_watching();
    root.lock_.acquire();
    root.stopping_ = false;
    root.lock_.release();
}

void ExecutorRootProbe::settle()
{
    const timespec nap = {0, 1000000};
    for (uint32_t looks = 0u; looks < 5000u && root.closing() != 0u; looks++) nanosleep(&nap, nullptr);
}

}
