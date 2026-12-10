#include "executor/shim/physical_device_identity.hpp"

#include "core/trace/function_scope.hpp"

#include <vulkan/vulkan.h>

namespace av {

PhysicalDeviceIdentity::PhysicalDeviceIdentity(VkInstance instance, VkPhysicalDevice physical)
    : uuid_(), render_minor_(-1), driver_(), dma_buf_driver_(), known_(false)
{
    AV_SCOPE("PhysicalDeviceIdentity::PhysicalDeviceIdentity");
    auto query = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2"));
    if (query == nullptr || physical == VK_NULL_HANDLE) return;
    VkPhysicalDeviceDrmPropertiesEXT node = {};
    node.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT;
    VkPhysicalDeviceIDProperties identity = {};
    identity.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
    identity.pNext = &node;
    VkPhysicalDeviceDriverProperties driver = {};
    driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
    node.pNext = &driver;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &identity;
    query(physical, &properties);
    uuid_ = DeviceUuid(identity.deviceUUID);
    render_minor_ = node.hasRender ? static_cast<int32_t>(node.renderMinor) : -1;
    driver_ = HostDriver(driver.driverID, driver.driverName, driver.driverInfo);
    learn_dma_buf_driver(instance, physical, DriverUuids(identity.driverUUID, identity.deviceUUID));
    known_ = true;
}

void PhysicalDeviceIdentity::learn_dma_buf_driver(VkInstance instance, VkPhysicalDevice physical,
                                                  const DriverUuids &own)
{
    AV_SCOPE("PhysicalDeviceIdentity::learn_dma_buf_driver");
    auto query = reinterpret_cast<PFN_vkGetPhysicalDeviceExternalBufferProperties>(
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceExternalBufferProperties"));
    if (query == nullptr) return;
    VkPhysicalDeviceExternalBufferInfo buffer = {};
    buffer.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO;
    buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    buffer.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    VkExternalBufferProperties answer = {};
    answer.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES;
    query(physical, &buffer, &answer);
    const VkExternalMemoryProperties &memory = answer.externalMemoryProperties;
    if ((memory.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) != 0u &&
        (memory.compatibleHandleTypes & VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT) != 0u)
        dma_buf_driver_ = own;
}

const DeviceUuid &PhysicalDeviceIdentity::uuid() const
{
    AV_SCOPE("PhysicalDeviceIdentity::uuid");
    return uuid_;
}

int32_t PhysicalDeviceIdentity::render_minor() const
{
    AV_SCOPE("PhysicalDeviceIdentity::render_minor");
    return render_minor_;
}

const HostDriver &PhysicalDeviceIdentity::driver() const
{
    AV_SCOPE("PhysicalDeviceIdentity::driver");
    return driver_;
}

// The driver and device whose OPAQUE_FD a dma-buf of this GPU also is, unknown where its driver keeps them apart.
const DriverUuids &PhysicalDeviceIdentity::dma_buf_driver() const
{
    AV_SCOPE("PhysicalDeviceIdentity::dma_buf_driver");
    return dma_buf_driver_;
}

bool PhysicalDeviceIdentity::is(const uint8_t *uuid) const
{
    AV_SCOPE("PhysicalDeviceIdentity::is");
    return known_ && uuid_.equals(uuid);
}

}
