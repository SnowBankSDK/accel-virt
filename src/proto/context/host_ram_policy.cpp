#include "proto/context/host_ram_policy.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

HostRamPolicy::HostRamPolicy() : reserve_mib_(0u)
{
    AV_SCOPE("HostRamPolicy::HostRamPolicy");
}

HostRamPolicy::HostRamPolicy(uint32_t reserve_mib) : reserve_mib_(reserve_mib)
{
    AV_SCOPE("HostRamPolicy::HostRamPolicy");
}

uint32_t HostRamPolicy::reserve_mib() const
{
    AV_SCOPE("HostRamPolicy::reserve_mib");
    return reserve_mib_;
}

uint64_t HostRamPolicy::reserve_for(uint64_t host_total) const
{
    AV_SCOPE("HostRamPolicy::reserve_for");
    if (reserve_mib_ != 0u) {
        const uint64_t asked = static_cast<uint64_t>(reserve_mib_) * mebibyte;
        return asked > least_reserve ? asked : least_reserve;
    }
    return host_total / auto_divisor > auto_floor ? host_total / auto_divisor : auto_floor;
}

uint64_t HostRamPolicy::floor_for(uint64_t host_total) const
{
    AV_SCOPE("HostRamPolicy::floor_for");
    if (host_total == 0u) return 0u;
    if (reserve_mib_ != 0u) return reserve_for(host_total);
    return host_total / floor_divisor > least_floor ? host_total / floor_divisor : least_floor;
}

uint64_t HostRamPolicy::budget_for(uint64_t host_total, uint64_t guest_ram) const
{
    AV_SCOPE("HostRamPolicy::budget_for");
    if (host_total == 0u) return 0u;
    const uint64_t taken = guest_ram > host_total ? host_total : guest_ram;
    const uint64_t reserve = reserve_for(host_total);
    const uint64_t left = host_total - taken;
    const uint64_t budget = left > reserve ? left - reserve : 0u;
    return budget > least_budget ? budget : least_budget;
}

// The budget is what a host that uses its reserve and no more has left. A host that uses more has less: what it
// has available now, less what the VM is owed of it, less the floor no guest work may take it below. A guest told more than that sizes its work by memory every request for which is then refused.
uint64_t HostRamPolicy::budget_within(uint64_t budget, uint64_t host_total, uint64_t available, uint64_t owed) const
{
    AV_SCOPE("HostRamPolicy::budget_within");
    if (budget == 0u || available == 0u) return budget;
    const uint64_t floor = floor_for(host_total);
    const uint64_t kept = owed > UINT64_MAX - floor ? UINT64_MAX : owed + floor;
    const uint64_t room = available > kept ? available - kept : 0u;
    const uint64_t within = room < budget ? room : budget;
    return within > least_budget ? within : least_budget;
}

// The video memory of a GPU whose memory is the host's RAM: the budget less the share staging and readback buffers
// keep, so that an application that fills the video memory is still given the buffer it reads it through.
uint64_t HostRamPolicy::video_share_of(uint64_t budget) const
{
    AV_SCOPE("HostRamPolicy::video_share_of");
    return budget > 2u * staging_share ? budget - staging_share : budget / 2u;
}

// The video memory Windows is told of a GPU whose memory is the host's RAM: the share of what the host has now, and
// no less than the least an application can use where the budget allows it.
uint64_t HostRamPolicy::video_told(uint64_t budget, uint64_t within) const
{
    AV_SCOPE("HostRamPolicy::video_told");
    const uint64_t whole = video_share_of(budget);
    const uint64_t measured = video_share_of(within);
    const uint64_t least = whole < least_video ? whole : least_video;
    return measured > least ? measured : least;
}

// What a VM has yet to take from the host's available memory: the guest's RAM it has not touched, which is the shared
// memory its process does not have in RAM, and the stack's share less what the process already has of its own.
uint64_t HostRamPolicy::owed_to(uint64_t guest_ram, uint64_t own_resident, uint64_t shared_resident) const
{
    AV_SCOPE("HostRamPolicy::owed_to");
    const uint64_t guest = guest_ram > shared_resident ? guest_ram - shared_resident : 0u;
    const uint64_t stack = stack_share > own_resident ? stack_share - own_resident : 0u;
    return guest > UINT64_MAX - stack ? UINT64_MAX : guest + stack;
}

}
