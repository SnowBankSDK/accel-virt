#ifndef AV_GUEST_DEVICE_HPP
#define AV_GUEST_DEVICE_HPP

#include "executor/shim/vulkan_device_table.hpp"
#include "executor/shim/vulkan_memory_import.hpp"

#include <stdint.h>
#include <vulkan/vulkan_core.h>

namespace av {

class SourceMemory;

class GuestDevice {
public:
    GuestDevice();
    GuestDevice(const GuestDevice &) = delete;
    GuestDevice &operator=(const GuestDevice &) = delete;

    [[nodiscard]] bool  load(VkInstance instance, VkPhysicalDevice physical, VkDevice device);
    VkDevice            device() const;
    VulkanDeviceTable  &table();
    VulkanMemoryImport &memory();
    uint32_t            import_type(const SourceMemory &blob, int fd) const;
    [[nodiscard]] bool  lose() const;
    void                note_invalid_shader_extension(bool enabled);
    VkResult            shader_refusal() const;
    void                enable_placement(bool enabled);
    bool                placement() const;
    void                hold_slots(uint32_t slots);
    uint32_t            slots() const;

private:
    VulkanDeviceTable  table_;
    VulkanMemoryImport memory_;
    bool               invalid_shader_extension_;
    bool               placement_;
    uint32_t           slots_;
};

}

#endif
