#include "executor/vulkan/guest_device.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/source_memory.hpp"

namespace av {

GuestDevice::GuestDevice()
    : device_(VK_NULL_HANDLE), entries_{}, table_(), memory_(table_), invalid_shader_extension_(false),
      placement_(false), slots_(0u)
{
    AV_SCOPE("GuestDevice::GuestDevice");
}

// Every extension command the device answers is resolved through the device itself, once, as it is made: its
// extensions are fixed then, and the entry points end with it.
void GuestDevice::open(VkDevice device)
{
    AV_SCOPE("GuestDevice::open");
    device_ = device;
    for (uint32_t slot = 0u; slot < vkproto::kDeviceEntryCount; slot++)
        entries_[slot] = vkGetDeviceProcAddr(device, vkproto::kDeviceEntryNames[slot]);
}

bool GuestDevice::load(VkInstance instance, VkPhysicalDevice physical)
{
    AV_SCOPE("GuestDevice::load");
    return table_.load(instance, physical, device_);
}

VkDevice GuestDevice::device() const
{
    AV_SCOPE("GuestDevice::device");
    return device_;
}

PFN_vkVoidFunction GuestDevice::entry(vkproto::DeviceEntry entry) const
{
    AV_SCOPE("GuestDevice::entry");
    return entries_[static_cast<uint32_t>(entry)];
}

VulkanDeviceTable &GuestDevice::table()
{
    AV_SCOPE("GuestDevice::table");
    return table_;
}

VulkanMemoryImport &GuestDevice::memory()
{
    AV_SCOPE("GuestDevice::memory");
    return memory_;
}

uint32_t GuestDevice::import_type(const SourceMemory &blob, int fd) const
{
    AV_SCOPE("GuestDevice::import_type");
    const uint32_t reported = memory_.dmabuf_types(fd);
    const uint32_t source = blob.memory_type();
    if (memory_.exported_here(fd) && source < VK_MAX_MEMORY_TYPES &&
        (reported == 0u || (reported & (1u << source)) != 0u))
        return source;
    return memory_.import_type(memory_.admitted(fd, reported != 0u ? reported : ~0u));
}

bool GuestDevice::lose() const
{
    AV_SCOPE("GuestDevice::lose");
    return table_.lose();
}

void GuestDevice::enable_placement(bool enabled)
{
    AV_SCOPE("GuestDevice::enable_placement");
    placement_ = enabled;
}

bool GuestDevice::placement() const
{
    AV_SCOPE("GuestDevice::placement");
    return placement_;
}

void GuestDevice::note_invalid_shader_extension(bool enabled)
{
    AV_SCOPE("GuestDevice::note_invalid_shader_extension");
    invalid_shader_extension_ = enabled;
}

VkResult GuestDevice::shader_refusal() const
{
    AV_SCOPE("GuestDevice::shader_refusal");
    return invalid_shader_extension_ ? VK_ERROR_INVALID_SHADER_NV : VK_ERROR_UNKNOWN;
}

void GuestDevice::hold_slots(uint32_t slots)
{
    AV_SCOPE("GuestDevice::hold_slots");
    slots_ = slots;
}

uint32_t GuestDevice::slots() const
{
    AV_SCOPE("GuestDevice::slots");
    return slots_;
}

}
