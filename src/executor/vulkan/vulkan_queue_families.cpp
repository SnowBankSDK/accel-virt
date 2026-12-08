#include "executor/vulkan/vulkan_queue_families.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr VkDeviceQueueCreateFlags known_queue_flags = VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT;

}

VulkanQueueFamilies::VulkanQueueFamilies(BlockSource &blocks)
    : physicals_(blocks, Pool::paged), devices_(blocks, Pool::paged), queues_(blocks, Pool::paged),
      pools_(blocks, Pool::paged)
{
    AV_SCOPE("VulkanQueueFamilies::VulkanQueueFamilies");
}

Status VulkanQueueFamilies::learn(uint64_t physical, const VkQueueFamilyProperties *offered, uint32_t count)
{
    AV_SCOPE("VulkanQueueFamilies::learn");
    if (physical == 0u || (offered == nullptr && count != 0u)) return Status::invalid_parameter;
    Offered learnt = {};
    learnt.count_ = count < most_families ? count : most_families;
    for (uint32_t family = 0u; family < learnt.count_; family++) {
        learnt.flags_[family] = offered[family].queueFlags;
        learnt.queues_[family] = offered[family].queueCount;
    }
    static_cast<void>(physicals_.erase(physical));
    uint32_t slot = 0u;
    return physicals_.insert(physical, learnt, slot);
}

bool VulkanQueueFamilies::Offered::offers(const VkDeviceQueueCreateInfo &queues) const
{
    AV_SCOPE("VulkanQueueFamilies::Offered::offers");
    const uint32_t family = queues.queueFamilyIndex;
    if (family >= count_ || (queues.flags & ~known_queue_flags) != 0u) return false;
    if ((queues.flags & VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT) != 0u && (flags_[family] & VK_QUEUE_PROTECTED_BIT) == 0u)
        return false;
    return queues.queueCount != 0u && queues.queueCount <= queues_[family];
}

// A barrier names a family to transfer ownership, or one of the special families that leave it alone or hand it
// outside Vulkan; the host driver looks every one of them up, even when source and destination are equal.
bool VulkanQueueFamilies::Offered::names(uint32_t family) const
{
    AV_SCOPE("VulkanQueueFamilies::Offered::names");
    return family == VK_QUEUE_FAMILY_IGNORED || family == VK_QUEUE_FAMILY_EXTERNAL ||
           family == VK_QUEUE_FAMILY_FOREIGN_EXT || family < count_;
}

// A concurrent resource lists at least two distinct families the physical device offers
// (VUID-VkBufferCreateInfo-sharingMode-00914, -01419); an exclusive one lists none the driver reads.
bool VulkanQueueFamilies::Offered::shares(VkSharingMode sharing, uint32_t count, const uint32_t *families) const
{
    AV_SCOPE("VulkanQueueFamilies::Offered::shares");
    if (sharing == VK_SHARING_MODE_EXCLUSIVE) return true;
    if (sharing != VK_SHARING_MODE_CONCURRENT || count < 2u || count > count_ || families == nullptr) return false;
    uint64_t named = 0u;
    for (uint32_t index = 0u; index < count; index++) {
        if (families[index] >= count_) return false;
        const uint64_t family = uint64_t{1} << families[index];
        if ((named & family) != 0u) return false;
        named |= family;
    }
    return true;
}

bool VulkanQueueFamilies::Member::shares_family(const Member &other) const
{
    AV_SCOPE("VulkanQueueFamilies::Member::shares_family");
    return device_ == other.device_ && family_ == other.family_;
}

// Each family is named once per protection (VUID-VkDeviceCreateInfo-queueFamilyIndex-02802), with no more queues
// than it offers (VUID-VkDeviceQueueCreateInfo-queueCount-00382).
bool VulkanQueueFamilies::admits(uint64_t physical, const VkDeviceCreateInfo &create) const
{
    AV_SCOPE("VulkanQueueFamilies::admits");
    const Offered *const offered = physicals_.find(physical);
    if (offered == nullptr || (create.queueCreateInfoCount != 0u && create.pQueueCreateInfos == nullptr)) return false;
    uint64_t named[2] = {0u, 0u};
    for (uint32_t index = 0u; index < create.queueCreateInfoCount; index++) {
        const VkDeviceQueueCreateInfo &queues = create.pQueueCreateInfos[index];
        if (!offered->offers(queues)) return false;
        uint64_t &taken = named[(queues.flags & VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT) != 0u ? 1u : 0u];
        const uint64_t family = uint64_t{1} << queues.queueFamilyIndex;
        if ((taken & family) != 0u) return false;
        taken |= family;
    }
    return true;
}

Status VulkanQueueFamilies::open(uint64_t device, uint64_t physical, const VkDeviceCreateInfo &create)
{
    AV_SCOPE("VulkanQueueFamilies::open");
    if (device == 0u || !admits(physical, create)) return Status::invalid_parameter;
    Created made = {};
    made.physical_ = physical;
    for (uint32_t index = 0u; index < create.queueCreateInfoCount; index++) {
        const VkDeviceQueueCreateInfo &queues = create.pQueueCreateInfos[index];
        uint32_t *const counts = (queues.flags & VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT) != 0u ? made.protected_ : made.plain_;
        counts[queues.queueFamilyIndex] = queues.queueCount;
    }
    close(device);
    uint32_t slot = 0u;
    return devices_.insert(device, made, slot);
}

void VulkanQueueFamilies::close(uint64_t device)
{
    AV_SCOPE("VulkanQueueFamilies::close");
    static_cast<void>(devices_.erase(device));
    static_cast<void>(queues_.erase_if([device](uint64_t, const Member &queue) { return queue.device_ == device; }));
    static_cast<void>(pools_.erase_if([device](uint64_t, const Member &pool) { return pool.device_ == device; }));
}

// A command pool's family must be one its device was created with (VUID-vkCreateCommandPool-queueFamilyIndex-01937).
bool VulkanQueueFamilies::holds_family(uint64_t device, uint32_t family) const
{
    AV_SCOPE("VulkanQueueFamilies::holds_family");
    const Created *const created = devices_.find(device);
    return created != nullptr && family < most_families && (created->plain_[family] | created->protected_[family]) != 0u;
}

// A queue is one the device was created with, of the protection it was created with
// (VUID-vkGetDeviceQueue-queueIndex-00385, VUID-VkDeviceQueueInfo2-queueIndex-01843).
bool VulkanQueueFamilies::admits_queue(uint64_t device, uint32_t family, uint32_t index,
                                       VkDeviceQueueCreateFlags flags) const
{
    AV_SCOPE("VulkanQueueFamilies::admits_queue");
    const Created *const created = devices_.find(device);
    if (created == nullptr || family >= most_families || (flags & ~known_queue_flags) != 0u) return false;
    const uint32_t made =
        (flags & VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT) != 0u ? created->protected_[family] : created->plain_[family];
    return index < made;
}

Status VulkanQueueFamilies::queue_made(uint64_t queue, uint64_t device, uint32_t family)
{
    AV_SCOPE("VulkanQueueFamilies::queue_made");
    if (queue == 0u || !holds_family(device, family)) return Status::invalid_parameter;
    static_cast<void>(queues_.erase(queue));
    uint32_t slot = 0u;
    return queues_.insert(queue, Member{device, family, 0u}, slot);
}

Status VulkanQueueFamilies::record(uint64_t pool, uint64_t device, uint32_t family)
{
    AV_SCOPE("VulkanQueueFamilies::record");
    const Offered *const offered = offered_to(device);
    if (pool == 0u || offered == nullptr || !holds_family(device, family)) return Status::invalid_parameter;
    const uint32_t flags = offered->flags_[family];
    const uint32_t implied = (flags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) != 0u ? VK_QUEUE_TRANSFER_BIT : 0u;
    static_cast<void>(pools_.erase(pool));
    uint32_t slot = 0u;
    return pools_.insert(pool, Member{device, family, flags | implied}, slot);
}

void VulkanQueueFamilies::forget(uint64_t pool)
{
    AV_SCOPE("VulkanQueueFamilies::forget");
    static_cast<void>(pools_.erase(pool));
}

// A command buffer the driver built for one family's ring runs only on a queue of that family
// (VUID-vkQueueSubmit-pCommandBuffers-00074).
bool VulkanQueueFamilies::runs_on(uint64_t pool, uint64_t queue) const
{
    AV_SCOPE("VulkanQueueFamilies::runs_on");
    const Member *const recorded = pools_.find(pool);
    const Member *const runs = queues_.find(queue);
    return recorded != nullptr && runs != nullptr && recorded->shares_family(*runs);
}

// A secondary command buffer is executed only by a primary of its own family (VUID-vkCmdExecuteCommands-pCommandBuffers-00094).
bool VulkanQueueFamilies::same_family(uint64_t pool, uint64_t other) const
{
    AV_SCOPE("VulkanQueueFamilies::same_family");
    const Member *const first = pools_.find(pool);
    const Member *const second = pools_.find(other);
    return first != nullptr && second != nullptr && first->shares_family(*second);
}

bool VulkanQueueFamilies::shares(uint64_t device, VkSharingMode sharing, uint32_t count, const uint32_t *families) const
{
    AV_SCOPE("VulkanQueueFamilies::shares");
    const Offered *const offered = offered_to(device);
    return offered != nullptr && offered->shares(sharing, count, families);
}

bool VulkanQueueFamilies::shares_on(uint64_t physical, VkSharingMode sharing, uint32_t count,
                                    const uint32_t *families) const
{
    AV_SCOPE("VulkanQueueFamilies::shares_on");
    const Offered *const offered = physicals_.find(physical);
    return offered != nullptr && offered->shares(sharing, count, families);
}

bool VulkanQueueFamilies::orders(uint64_t device, uint32_t buffer_count, const VkBufferMemoryBarrier *buffers,
                                 uint32_t image_count, const VkImageMemoryBarrier *images) const
{
    AV_SCOPE("VulkanQueueFamilies::orders");
    const Offered *const offered = offered_to(device);
    if (offered == nullptr) return false;
    for (uint32_t index = 0u; index < buffer_count; index++)
        if (!offered->names(buffers[index].srcQueueFamilyIndex) || !offered->names(buffers[index].dstQueueFamilyIndex))
            return false;
    for (uint32_t index = 0u; index < image_count; index++)
        if (!offered->names(images[index].srcQueueFamilyIndex) || !offered->names(images[index].dstQueueFamilyIndex))
            return false;
    return true;
}

bool VulkanQueueFamilies::orders(uint64_t device, const VkDependencyInfo &dependency) const
{
    AV_SCOPE("VulkanQueueFamilies::orders");
    const Offered *const offered = offered_to(device);
    if (offered == nullptr) return false;
    for (uint32_t index = 0u; index < dependency.bufferMemoryBarrierCount; index++) {
        const VkBufferMemoryBarrier2 &barrier = dependency.pBufferMemoryBarriers[index];
        if (!offered->names(barrier.srcQueueFamilyIndex) || !offered->names(barrier.dstQueueFamilyIndex)) return false;
    }
    for (uint32_t index = 0u; index < dependency.imageMemoryBarrierCount; index++) {
        const VkImageMemoryBarrier2 &barrier = dependency.pImageMemoryBarriers[index];
        if (!offered->names(barrier.srcQueueFamilyIndex) || !offered->names(barrier.dstQueueFamilyIndex)) return false;
    }
    return true;
}

const VulkanQueueFamilies::Offered *VulkanQueueFamilies::offered_to(uint64_t device) const
{
    AV_SCOPE("VulkanQueueFamilies::offered_to");
    const Created *const created = devices_.find(device);
    return created != nullptr ? physicals_.find(created->physical_) : nullptr;
}

void VulkanQueueFamilies::clear()
{
    AV_SCOPE("VulkanQueueFamilies::clear");
    pools_.clear();
    queues_.clear();
    devices_.clear();
    physicals_.clear();
}

uint32_t VulkanQueueFamilies::flags_of(uint64_t pool) const
{
    AV_SCOPE("VulkanQueueFamilies::flags_of");
    const Member *const recorded = pools_.find(pool);
    return recorded != nullptr ? recorded->flags_ : 0u;
}

uint32_t VulkanQueueFamilies::count() const
{
    AV_SCOPE("VulkanQueueFamilies::count");
    return pools_.count();
}

// Every queue and pool belongs to an open device, and every open device to a physical device whose families are known.
bool VulkanQueueFamilies::invariants_hold() const
{
    AV_SCOPE("VulkanQueueFamilies::invariants_hold");
    bool held = physicals_.invariants_hold() && devices_.invariants_hold() && queues_.invariants_hold() &&
                pools_.invariants_hold();
    devices_.for_each([&](uint64_t, const Created &created) { held = held && physicals_.find(created.physical_) != nullptr; });
    queues_.for_each([&](uint64_t, const Member &queue) { held = held && holds_family(queue.device_, queue.family_); });
    pools_.for_each([&](uint64_t, const Member &pool) { held = held && holds_family(pool.device_, pool.family_); });
    return held;
}

}
