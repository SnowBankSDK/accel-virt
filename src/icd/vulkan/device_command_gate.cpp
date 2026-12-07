#include "icd/vulkan/device_command_gate.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/generated/vulkan/vk_command_extensions.h"
#include "proto/generated/vulkan/vk_command_names.h"

namespace av::icd {

namespace {

struct LocalCommand {
    const char *command_;
    const char *extension_;
};

// Commands of the driver's own making that the host never sees, so the wire's tables do not name what they need.
constexpr LocalCommand local_commands[] = {
    {"vkCreateSwapchainKHR", "VK_KHR_swapchain"},
    {"vkDestroySwapchainKHR", "VK_KHR_swapchain"},
    {"vkGetSwapchainImagesKHR", "VK_KHR_swapchain"},
    {"vkAcquireNextImageKHR", "VK_KHR_swapchain"},
    {"vkQueuePresentKHR", "VK_KHR_swapchain"},
    {"vkGetMemoryWin32HandleKHR", "VK_KHR_external_memory_win32"},
    {"vkGetMemoryWin32HandlePropertiesKHR", "VK_KHR_external_memory_win32"},
    {"vkGetSemaphoreWin32HandleKHR", "VK_KHR_external_semaphore_win32"},
    {"vkImportSemaphoreWin32HandleKHR", "VK_KHR_external_semaphore_win32"},
    {"vkGetBufferOpaqueCaptureDescriptorDataEXT", "VK_EXT_descriptor_buffer"},
    {"vkGetImageOpaqueCaptureDescriptorDataEXT", "VK_EXT_descriptor_buffer"},
    {"vkGetImageViewOpaqueCaptureDescriptorDataEXT", "VK_EXT_descriptor_buffer"},
    {"vkGetSamplerOpaqueCaptureDescriptorDataEXT", "VK_EXT_descriptor_buffer"},
    {"vkGetAccelerationStructureOpaqueCaptureDescriptorDataEXT", "VK_EXT_descriptor_buffer"},
};

// Extensions the guest keeps to itself, which the wire's slots do not number.
constexpr const char *guest_extensions[] = {"VK_KHR_external_memory_win32", "VK_KHR_external_semaphore_win32"};
constexpr uint32_t    guest_extension_count = sizeof guest_extensions / sizeof guest_extensions[0];

// The command ids are numbered without gaps from the first; a run this long with none known is past the last.
constexpr uint32_t first_command = 0x00010001u;
constexpr uint32_t unknown_run = 64u;

}

DeviceCommandGate::DeviceCommandGate() : host_(0u), guest_(0u)
{
    AV_SCOPE("DeviceCommandGate::DeviceCommandGate");
}

void DeviceCommandGate::enable(const char *const *names, uint32_t count)
{
    AV_SCOPE("DeviceCommandGate::enable");
    host_ = 0u;
    guest_ = 0u;
    if (names == nullptr) return;
    for (uint32_t index = 0u; index < count; index++) {
        if (names[index] == nullptr) continue;
        const uint16_t slot = vkproto::device_extension_slot(names[index]);
        if (slot != vkproto::kNoExtensionSlot) host_ |= uint64_t{1} << slot;
        for (uint32_t guest = 0u; guest < guest_extension_count; guest++)
            if (__builtin_strcmp(names[index], guest_extensions[guest]) == 0) guest_ |= 1u << guest;
    }
}

// What neither table names needs no extension: a core command, or one of the driver's own.
bool DeviceCommandGate::admits(const char *name) const
{
    AV_SCOPE("DeviceCommandGate::admits");
    if (name == nullptr) return false;
    for (const LocalCommand &local : local_commands)
        if (__builtin_strcmp(local.command_, name) == 0) return enabled(local.extension_);
    const uint32_t id = command_id(name);
    if (id == 0u) return true;
    const vkproto::CommandExtensions needed = vkproto::command_extensions(id);
    if (needed.owner != vkproto::CommandOwner::device) return true;
    for (uint16_t index = 0u; index < needed.count; index++)
        if ((host_ >> needed.slots[index] & 1u) != 0u) return true;
    return false;
}

bool DeviceCommandGate::enabled(const char *extension) const
{
    AV_SCOPE("DeviceCommandGate::enabled");
    const uint16_t slot = vkproto::device_extension_slot(extension);
    if (slot != vkproto::kNoExtensionSlot) return (host_ >> slot & 1u) != 0u;
    for (uint32_t guest = 0u; guest < guest_extension_count; guest++)
        if (__builtin_strcmp(extension, guest_extensions[guest]) == 0) return (guest_ >> guest & 1u) != 0u;
    return false;
}

uint32_t DeviceCommandGate::command_id(const char *name) const
{
    AV_SCOPE("DeviceCommandGate::command_id");
    uint32_t unknown = 0u;
    for (uint32_t id = first_command; unknown < unknown_run; id++) {
        if (!vkproto::knows_command(id)) {
            unknown++;
            continue;
        }
        unknown = 0u;
        if (__builtin_strcmp(vkproto::cmd_id_to_string(id), name) == 0) return id;
    }
    return 0u;
}

bool DeviceCommandGate::invariants_hold() const
{
    AV_SCOPE("DeviceCommandGate::invariants_hold");
    if (vkproto::kDeviceExtensionSlots < 64u && (host_ >> vkproto::kDeviceExtensionSlots) != 0u) return false;
    return (guest_ >> guest_extension_count) == 0u;
}

}
