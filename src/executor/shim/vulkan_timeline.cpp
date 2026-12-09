#include "executor/shim/vulkan_timeline.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "executor/shim/vulkan_device_table.hpp"


namespace av {

VulkanTimeline::VulkanTimeline() : table_(nullptr), semaphore_(VK_NULL_HANDLE)
{
    AV_SCOPE("VulkanTimeline::VulkanTimeline");
}

VulkanTimeline::~VulkanTimeline()
{
    AV_SCOPE("VulkanTimeline::~VulkanTimeline");
    release();
}

bool VulkanTimeline::make(const VulkanDeviceTable &table)
{
    AV_SCOPE("VulkanTimeline::make");
    return create(table, nullptr);
}

// Drivers that cannot export a timeline (lavapipe among them) refuse this one, so only a timeline that another device
// or process imports is made exportable.
bool VulkanTimeline::make_exportable(const VulkanDeviceTable &table)
{
    AV_SCOPE("VulkanTimeline::make_exportable");
    const VkExportSemaphoreCreateInfo exported = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, nullptr,
                                                  VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
    return create(table, &exported);
}

bool VulkanTimeline::create(const VulkanDeviceTable &table, const void *chain)
{
    AV_SCOPE("VulkanTimeline::create");
    if (made()) return false;
    const VkSemaphoreTypeCreateInfo typed = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, chain,
                                             VK_SEMAPHORE_TYPE_TIMELINE, 0u};
    if (!table.create_semaphore(&typed, semaphore_)) return false;
    table_ = &table;
    return true;
}

bool VulkanTimeline::import_payload(const VulkanDeviceTable &table, const SharedPayload &payload)
{
    AV_SCOPE("VulkanTimeline::import_payload");
    if (!payload.held() || !create(table, nullptr)) return false;
    if (!table.import_semaphore_payload(semaphore_, payload)) {
        release();
        return false;
    }
    return true;
}

bool VulkanTimeline::export_payload(SharedPayload &payload) const
{
    AV_SCOPE("VulkanTimeline::export_payload");
    return table_ != nullptr && table_->semaphore_payload(semaphore_, payload);
}

bool VulkanTimeline::wait(uint64_t value, uint64_t nanoseconds) const
{
    AV_SCOPE("VulkanTimeline::wait");
    return value == 0u || (table_ != nullptr && table_->wait_semaphore(semaphore_, value, nanoseconds));
}

void VulkanTimeline::release()
{
    AV_SCOPE("VulkanTimeline::release");
    if (table_ != nullptr) table_->destroy_semaphore(semaphore_);
    table_ = nullptr;
    semaphore_ = VK_NULL_HANDLE;
}

bool VulkanTimeline::made() const
{
    AV_SCOPE("VulkanTimeline::made");
    return semaphore_ != VK_NULL_HANDLE;
}

VkSemaphore VulkanTimeline::semaphore() const
{
    AV_SCOPE("VulkanTimeline::semaphore");
    return semaphore_;
}

}
