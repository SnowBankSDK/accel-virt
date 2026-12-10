#ifndef AV_PHYSICAL_DEVICE_IDENTITY_HPP
#define AV_PHYSICAL_DEVICE_IDENTITY_HPP

#include "executor/host_driver.hpp"
#include "executor/sharing/driver_uuids.hpp"
#include "proto/context/device_uuid.hpp"

#include <stdint.h>
#include <vulkan/vulkan_core.h>

namespace av {

// A GPU as the host's Vulkan names it. A dma-buf it exports is also an OPAQUE_FD of its driver only where that driver
// says the two handle types are one: an OPAQUE_FD is what EXT_external_objects_fd lets a GL import, and NVIDIA's are
// handles of its own, which no dma-buf is.
class PhysicalDeviceIdentity {
public:
    PhysicalDeviceIdentity(VkInstance instance, VkPhysicalDevice physical);

    bool              is(const uint8_t *uuid) const;
    const DeviceUuid &uuid() const;
    int32_t           render_minor() const;
    const HostDriver &driver() const;
    const DriverUuids &dma_buf_driver() const;

private:
    void learn_dma_buf_driver(VkInstance instance, VkPhysicalDevice physical, const DriverUuids &own);

    DeviceUuid  uuid_;
    int32_t     render_minor_;
    HostDriver  driver_;
    DriverUuids dma_buf_driver_;
    bool        known_;
};

}

#endif
