#include "executor/vulkan/vulkan_timeline_waits.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

bool timeline_type(const void *chain)
{
    AV_SCOPE("timeline_type");
    for (auto *link = static_cast<const VkBaseInStructure *>(chain); link != nullptr; link = link->pNext)
        if (link->sType == VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO)
            return reinterpret_cast<const VkSemaphoreTypeCreateInfo *>(link)->semaphoreType ==
                   VK_SEMAPHORE_TYPE_TIMELINE;
    return false;
}

const VkTimelineSemaphoreSubmitInfo *values_of(const void *chain)
{
    AV_SCOPE("values_of");
    for (auto *link = static_cast<const VkBaseInStructure *>(chain); link != nullptr; link = link->pNext)
        if (link->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO)
            return reinterpret_cast<const VkTimelineSemaphoreSubmitInfo *>(link);
    return nullptr;
}

}

VulkanTimelineWaits::VulkanTimelineWaits(BlockSource &blocks) : lines_(blocks, Pool::paged)
{
    AV_SCOPE("VulkanTimelineWaits::VulkanTimelineWaits");
}

Status VulkanTimelineWaits::made(uint64_t device, uint64_t semaphore, const void *chain)
{
    AV_SCOPE("VulkanTimelineWaits::made");
    if (device == 0u || semaphore == 0u || !timeline_type(chain)) return Status::ok;
    uint32_t slot = 0u;
    return lines_.insert(semaphore, Line{device, 0u}, slot);
}

void VulkanTimelineWaits::raise(uint64_t semaphore, uint64_t value)
{
    AV_SCOPE("VulkanTimelineWaits::raise");
    Line *const line = lines_.find(semaphore);
    if (line != nullptr && value > line->waited_) line->waited_ = value;
}

template <typename Info> void VulkanTimelineWaits::waited_on_chained_values(const Info *infos, uint32_t count)
{
    AV_SCOPE("VulkanTimelineWaits::waited_on_chained_values");
    if (lines_.count() == 0u || infos == nullptr) return;
    for (uint32_t at = 0u; at < count; at++) {
        const VkTimelineSemaphoreSubmitInfo *const values = values_of(infos[at].pNext);
        if (values == nullptr || values->pWaitSemaphoreValues == nullptr || infos[at].pWaitSemaphores == nullptr)
            continue;
        const uint32_t listed = values->waitSemaphoreValueCount < infos[at].waitSemaphoreCount
                                    ? values->waitSemaphoreValueCount
                                    : infos[at].waitSemaphoreCount;
        for (uint32_t index = 0u; index < listed; index++)
            raise(number(infos[at].pWaitSemaphores[index]), values->pWaitSemaphoreValues[index]);
    }
}

void VulkanTimelineWaits::waited(const VkSubmitInfo *submits, uint32_t count)
{
    AV_SCOPE("VulkanTimelineWaits::waited");
    waited_on_chained_values(submits, count);
}

void VulkanTimelineWaits::waited(const VkBindSparseInfo *binds, uint32_t count)
{
    AV_SCOPE("VulkanTimelineWaits::waited");
    waited_on_chained_values(binds, count);
}

void VulkanTimelineWaits::waited(const VkSubmitInfo2 *submits, uint32_t count)
{
    AV_SCOPE("VulkanTimelineWaits::waited");
    if (lines_.count() == 0u || submits == nullptr) return;
    for (uint32_t at = 0u; at < count; at++) {
        if (submits[at].pWaitSemaphoreInfos == nullptr) continue;
        for (uint32_t index = 0u; index < submits[at].waitSemaphoreInfoCount; index++) {
            const VkSemaphoreSubmitInfo &wait = submits[at].pWaitSemaphoreInfos[index];
            raise(number(wait.semaphore), wait.value);
        }
    }
}

bool VulkanTimelineWaits::awaited(uint64_t device) const
{
    AV_SCOPE("VulkanTimelineWaits::awaited");
    bool found = false;
    lines_.for_each([device, &found](uint64_t, const Line &line) {
        found = found || (line.device_ == device && line.waited_ != 0u);
    });
    return found;
}

uint32_t VulkanTimelineWaits::release(VkDevice device)
{
    AV_SCOPE("VulkanTimelineWaits::release");
    uint32_t signalled = 0u;
    lines_.for_each([device, &signalled](uint64_t semaphore, const Line &line) {
        if (line.device_ != number(device) || line.waited_ == 0u) return;
        const VkSemaphore handle = reinterpret_cast<VkSemaphore>(semaphore);
        uint64_t          reached = 0u;
        if (::vkGetSemaphoreCounterValue(device, handle, &reached) != VK_SUCCESS || reached >= line.waited_) return;
        const VkSemaphoreSignalInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, handle, line.waited_};
        if (::vkSignalSemaphore(device, &signal) == VK_SUCCESS) signalled++;
    });
    return signalled;
}

void VulkanTimelineWaits::forget(uint64_t semaphore)
{
    AV_SCOPE("VulkanTimelineWaits::forget");
    static_cast<void>(lines_.erase(semaphore));
}

void VulkanTimelineWaits::forget_device(uint64_t device)
{
    AV_SCOPE("VulkanTimelineWaits::forget_device");
    static_cast<void>(lines_.erase_if([device](uint64_t, const Line &line) { return line.device_ == device; }));
}

void VulkanTimelineWaits::clear()
{
    AV_SCOPE("VulkanTimelineWaits::clear");
    lines_.clear();
}

uint32_t VulkanTimelineWaits::count() const
{
    AV_SCOPE("VulkanTimelineWaits::count");
    return lines_.count();
}

bool VulkanTimelineWaits::invariants_hold() const
{
    AV_SCOPE("VulkanTimelineWaits::invariants_hold");
    bool named = true;
    lines_.for_each([&named](uint64_t semaphore, const Line &line) {
        named = named && semaphore != 0u && line.device_ != 0u;
    });
    return named && lines_.invariants_hold();
}

}
