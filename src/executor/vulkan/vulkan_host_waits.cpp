#include "executor/vulkan/vulkan_host_waits.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

VulkanHostWaits::VulkanHostWaits(BlockSource &blocks) : waits_(blocks, Pool::paged), waiting_(0u)
{
    AV_SCOPE("VulkanHostWaits::VulkanHostWaits");
}

// A wait on an event its own buffer set earlier is met on the GPU, so only a wait nothing before it sets is noted.
Status VulkanHostWaits::record(uint64_t buffer, uint64_t event)
{
    AV_SCOPE("VulkanHostWaits::record");
    if (buffer == 0u || event == 0u) return Status::invalid_parameter;
    if (holds(buffer, event, Role::set) || holds(buffer, event, Role::wait)) return Status::ok;
    const Status kept = waits_.append(Wait{buffer, event, Role::wait});
    if (kept == Status::ok) waiting_++;
    return kept;
}

Status VulkanHostWaits::record_set(uint64_t buffer, uint64_t event)
{
    AV_SCOPE("VulkanHostWaits::record_set");
    if (buffer == 0u || event == 0u) return Status::invalid_parameter;
    if (holds(buffer, event, Role::set)) return Status::ok;
    return waits_.append(Wait{buffer, event, Role::set});
}

Status VulkanHostWaits::inherit(uint64_t primary, uint64_t secondary)
{
    AV_SCOPE("VulkanHostWaits::inherit");
    Status inherited = Status::ok;
    for (uint32_t index = 0u; index < waits_.size() && inherited == Status::ok; index++) {
        const Wait wait = waits_.at(index);
        if (wait.buffer_ != secondary) continue;
        inherited = wait.role_ == Role::wait ? record(primary, wait.event_) : record_set(primary, wait.event_);
    }
    return inherited;
}

void VulkanHostWaits::forget_set(uint64_t buffer, uint64_t event)
{
    AV_SCOPE("VulkanHostWaits::forget_set");
    for (uint32_t index = waits_.size(); index != 0u; index--) {
        const Wait &wait = waits_.at(index - 1u);
        if (wait.buffer_ == buffer && wait.event_ == event && wait.role_ == Role::set) remove(index - 1u);
    }
}

void VulkanHostWaits::forget_buffer(uint64_t buffer)
{
    AV_SCOPE("VulkanHostWaits::forget_buffer");
    for (uint32_t index = waits_.size(); index != 0u; index--)
        if (waits_.at(index - 1u).buffer_ == buffer) remove(index - 1u);
}

void VulkanHostWaits::forget_event(uint64_t event)
{
    AV_SCOPE("VulkanHostWaits::forget_event");
    for (uint32_t index = waits_.size(); index != 0u; index--)
        if (waits_.at(index - 1u).event_ == event) remove(index - 1u);
}

void VulkanHostWaits::clear()
{
    AV_SCOPE("VulkanHostWaits::clear");
    waits_.clear();
    waiting_ = 0u;
}

bool VulkanHostWaits::waits(uint64_t buffer, uint64_t event) const
{
    AV_SCOPE("VulkanHostWaits::waits");
    return holds(buffer, event, Role::wait);
}

bool VulkanHostWaits::sets(uint64_t buffer, uint64_t event) const
{
    AV_SCOPE("VulkanHostWaits::sets");
    return holds(buffer, event, Role::set);
}

bool VulkanHostWaits::any() const
{
    AV_SCOPE("VulkanHostWaits::any");
    return waiting_ != 0u;
}

uint32_t VulkanHostWaits::count() const
{
    AV_SCOPE("VulkanHostWaits::count");
    return waiting_;
}

bool VulkanHostWaits::holds(uint64_t buffer, uint64_t event, Role role) const
{
    AV_SCOPE("VulkanHostWaits::holds");
    for (const Wait &wait : waits_)
        if (wait.buffer_ == buffer && wait.event_ == event && wait.role_ == role) return true;
    return false;
}

void VulkanHostWaits::remove(uint32_t index)
{
    AV_SCOPE("VulkanHostWaits::remove");
    if (waits_.at(index).role_ == Role::wait) waiting_--;
    waits_.remove_swap(index);
}

bool VulkanHostWaits::invariants_hold() const
{
    AV_SCOPE("VulkanHostWaits::invariants_hold");
    uint32_t waiting = 0u;
    for (uint32_t index = 0u; index < waits_.size(); index++) {
        if (waits_.at(index).buffer_ == 0u || waits_.at(index).event_ == 0u) return false;
        if (waits_.at(index).role_ == Role::wait) waiting++;
    }
    return waiting == waiting_ && waits_.invariants_hold();
}

}
