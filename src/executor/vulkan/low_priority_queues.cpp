#include "executor/vulkan/low_priority_queues.hpp"

#include "core/trace/function_scope.hpp"

#include <string.h>

namespace av {

namespace {

constexpr uint32_t most_extensions = 512u;

bool prioritises(const void *link)
{
    AV_SCOPE("prioritises");
    return link != nullptr &&
           static_cast<const VkBaseInStructure *>(link)->sType == VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO;
}

// A chain holds a structure type once, so a priority the guest chained is lowered where it is, not chained again.
bool lowered_in_place(const void *chain)
{
    AV_SCOPE("lowered_in_place");
    bool found = false;
    for (auto *link = static_cast<const VkBaseInStructure *>(chain); link != nullptr; link = link->pNext) {
        if (!prioritises(link)) continue;
        const_cast<VkDeviceQueueGlobalPriorityCreateInfoKHR *>(
            reinterpret_cast<const VkDeviceQueueGlobalPriorityCreateInfoKHR *>(link))
            ->globalPriority = VK_QUEUE_GLOBAL_PRIORITY_LOW;
        found = true;
    }
    return found;
}

}

LowPriorityQueues::LowPriorityQueues() : infos_{}, priorities_{}, extension_(nullptr)
{
    AV_SCOPE("LowPriorityQueues::LowPriorityQueues");
}

bool LowPriorityQueues::offered_by(VkPhysicalDevice physical)
{
    AV_SCOPE("LowPriorityQueues::offered_by");
    extension_ = nullptr;
    uint32_t count = 0u;
    if (::vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr) != VK_SUCCESS || count == 0u ||
        count > most_extensions)
        return false;
    VkExtensionProperties listed[most_extensions];
    if (::vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, listed) != VK_SUCCESS) return false;
    for (uint32_t at = 0u; at < count; at++) {
        if (strcmp(listed[at].extensionName, VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME) == 0) {
            extension_ = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
            return true;
        }
        if (strcmp(listed[at].extensionName, VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME) == 0)
            extension_ = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
    }
    return extension_ != nullptr;
}

const char *LowPriorityQueues::extension() const
{
    AV_SCOPE("LowPriorityQueues::extension");
    return extension_;
}

bool LowPriorityQueues::apply(VkDeviceCreateInfo &create)
{
    AV_SCOPE("LowPriorityQueues::apply");
    if (extension_ == nullptr || create.queueCreateInfoCount == 0u || create.queueCreateInfoCount > most_queue_infos)
        return false;
    for (uint32_t at = 0u; at < create.queueCreateInfoCount; at++) {
        infos_[at] = create.pQueueCreateInfos[at];
        if (lowered_in_place(infos_[at].pNext)) continue;
        priorities_[at] = {};
        priorities_[at].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO;
        priorities_[at].pNext = infos_[at].pNext;
        priorities_[at].globalPriority = VK_QUEUE_GLOBAL_PRIORITY_LOW;
        infos_[at].pNext = &priorities_[at];
    }
    create.pQueueCreateInfos = infos_;
    return true;
}

void LowPriorityQueues::strip(const VkDeviceCreateInfo &create) const
{
    AV_SCOPE("LowPriorityQueues::strip");
    // A device made without the host's priority is made without the guest's too, so the guest cannot raise its queues.
    for (uint32_t at = 0u; at < create.queueCreateInfoCount && create.pQueueCreateInfos != nullptr; at++) {
        auto &info = const_cast<VkDeviceQueueCreateInfo &>(create.pQueueCreateInfos[at]);
        while (prioritises(info.pNext)) info.pNext = static_cast<const VkBaseInStructure *>(info.pNext)->pNext;
        for (auto *link = const_cast<VkBaseInStructure *>(static_cast<const VkBaseInStructure *>(info.pNext));
             link != nullptr; link = const_cast<VkBaseInStructure *>(link->pNext))
            while (prioritises(link->pNext)) link->pNext = link->pNext->pNext;
    }
}

bool LowPriorityQueues::invariants_hold() const
{
    AV_SCOPE("LowPriorityQueues::invariants_hold");
    return extension_ == nullptr || strncmp(extension_, "VK_", 3u) == 0;
}

}
