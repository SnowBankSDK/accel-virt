#include "executor/shim/vulkan_memory_import.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/owned_fd.hpp"
#include "executor/shim/vulkan_device_table.hpp"

namespace av {

VulkanMemoryImport::VulkanMemoryImport(const VulkanDeviceTable &table) : table_(table), payload_file_(), held_(0u)
{
    AV_SCOPE("VulkanMemoryImport::VulkanMemoryImport");
}

bool VulkanMemoryImport::imports() const
{
    AV_SCOPE("VulkanMemoryImport::imports");
    return table_.imports_dma_bufs();
}

uint32_t VulkanMemoryImport::dmabuf_types(int fd) const
{
    AV_SCOPE("VulkanMemoryImport::dmabuf_types");
    return table_.dma_buf_types(fd);
}

uint32_t VulkanMemoryImport::import_type(uint32_t allowed) const
{
    AV_SCOPE("VulkanMemoryImport::import_type");
    return table_.import_type(allowed);
}

uint32_t VulkanMemoryImport::admitted(int fd, uint32_t allowed) const
{
    AV_SCOPE("VulkanMemoryImport::admitted");
    return table_.admitted(fd, allowed);
}

bool VulkanMemoryImport::exported_here(int fd) const
{
    AV_SCOPE("VulkanMemoryImport::exported_here");
    return table_.exported_here(fd);
}

bool VulkanMemoryImport::import_dmabuf(OwnedFd &descriptor, uint64_t size, uint32_t memory_type, uint64_t &memory)
{
    AV_SCOPE("VulkanMemoryImport::import_dmabuf");
    VkPhysicalDeviceMemoryProperties host = {};
    table_.memory_properties(host);
    if (memory_type >= host.memoryTypeCount ||
        (host.memoryTypes[memory_type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0u)
        return false;
    VkDeviceMemory made = VK_NULL_HANDLE;
    if (!table_.import_memory(descriptor, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, size, memory_type, nullptr,
                              made))
        return false;
    memory = reinterpret_cast<uint64_t>(made);
    held_++;
    return true;
}

void VulkanMemoryImport::release(uint64_t memory)
{
    AV_SCOPE("VulkanMemoryImport::release");
    table_.free_memory(reinterpret_cast<VkDeviceMemory>(memory));
    held_--;
}

VkExternalMemoryHandleTypeFlags VulkanMemoryImport::buffer_external_types(const VkBufferCreateInfo &create,
                                                                   VkExternalMemoryHandleTypeFlagBits type) const
{
    AV_SCOPE("VulkanMemoryImport::buffer_external_types");
    const VkPhysicalDevice physical = table_.physical();
    if (physical == VK_NULL_HANDLE) return 0u;
    VkPhysicalDeviceExternalBufferInfo buffer = {};
    buffer.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO;
    buffer.flags = create.flags;
    buffer.usage = create.usage;
    buffer.handleType = type;
    VkExternalBufferProperties answer = {};
    answer.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES;
    ::vkGetPhysicalDeviceExternalBufferProperties(physical, &buffer, &answer);
    return (answer.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) != 0u
               ? static_cast<VkExternalMemoryHandleTypeFlags>(type)
               : 0u;
}

VkExternalMemoryHandleTypeFlags VulkanMemoryImport::image_external_types(const VkImageCreateInfo &create,
                                                                  VkExternalMemoryHandleTypeFlagBits type) const
{
    AV_SCOPE("VulkanMemoryImport::image_external_types");
    const VkPhysicalDevice physical = table_.physical();
    if (physical == VK_NULL_HANDLE) return 0u;
    VkPhysicalDeviceExternalImageFormatInfo external = {};
    external.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO;
    external.handleType = type;
    VkPhysicalDeviceImageFormatInfo2 format = {};
    format.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
    format.pNext = &external;
    format.format = create.format;
    format.type = create.imageType;
    format.tiling = create.tiling;
    format.usage = create.usage;
    format.flags = create.flags;
    VkExternalImageFormatProperties answer = {};
    answer.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES;
    VkImageFormatProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
    properties.pNext = &answer;
    if (::vkGetPhysicalDeviceImageFormatProperties2(physical, &format, &properties) != VK_SUCCESS) return 0u;
    return (answer.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) != 0u
               ? static_cast<VkExternalMemoryHandleTypeFlags>(type)
               : 0u;
}

bool VulkanMemoryImport::export_memory(uint64_t memory, VkExternalMemoryHandleTypeFlagBits type, OwnedFd &descriptor)
{
    AV_SCOPE("VulkanMemoryImport::export_memory");
    int        fd = -1;
    const bool exported = table_.memory_fd(reinterpret_cast<VkDeviceMemory>(memory), type, fd);
    descriptor.hold(fd);
    return exported;
}

bool VulkanMemoryImport::export_semaphore(uint64_t semaphore, OwnedFd &descriptor)
{
    AV_SCOPE("VulkanMemoryImport::export_semaphore");
    int        fd = -1;
    const bool exported =
        table_.semaphore_fd(reinterpret_cast<VkSemaphore>(semaphore), VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT, fd);
    descriptor.hold(fd);
    return exported;
}

bool VulkanMemoryImport::import_shared_memory(int fd, VkExternalMemoryHandleTypeFlagBits type, uint64_t size,
                                              uint32_t memory_type, uint64_t &memory, uint64_t &bytes)
{
    AV_SCOPE("VulkanMemoryImport::import_shared_memory");
    OwnedFd        copy;
    VkDeviceMemory made = VK_NULL_HANDLE;
    if (!copy.hold_copy(fd)) return false;
    const uint64_t whole = type == VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT ? copy.payload(size) : size;
    if (!table_.import_memory(copy, type, whole, memory_type, nullptr, made)) return false;
    memory = reinterpret_cast<uint64_t>(made);
    bytes = whole;
    held_++;
    return true;
}

bool VulkanMemoryImport::import_dedicated(int fd, uint64_t size, uint32_t memory_type, uint64_t image, uint64_t &memory)
{
    AV_SCOPE("VulkanMemoryImport::import_dedicated");
    OwnedFd                             copy;
    VkDeviceMemory                      made = VK_NULL_HANDLE;
    const VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr,
                                                     reinterpret_cast<VkImage>(image), VK_NULL_HANDLE};
    if (!copy.hold_copy(fd) ||
        !table_.import_memory(copy, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, size, memory_type, &dedicated, made))
        return false;
    memory = reinterpret_cast<uint64_t>(made);
    held_++;
    return true;
}

void VulkanMemoryImport::destroy_semaphore(uint64_t semaphore)
{
    AV_SCOPE("VulkanMemoryImport::destroy_semaphore");
    if (semaphore == 0u) return;
    table_.destroy_semaphore(reinterpret_cast<VkSemaphore>(semaphore));
    held_--;
}

// Handed a descriptor that is no semaphore payload, NVIDIA 620 refuses it and then every later semaphore import of
// the device until the semaphore it was refused into is destroyed. The specification lets an OPAQUE_FD import take
// only a payload a driver exported, so a descriptor not opened on the file this driver's own payloads are opened on
// never reaches it.
bool VulkanMemoryImport::import_semaphore_payload(int fd, uint64_t semaphore)
{
    AV_SCOPE("VulkanMemoryImport::import_semaphore_payload");
    OwnedFd copy;
    if (semaphore == 0u || !copy.hold_copy(fd)) return false;
    const auto into = reinterpret_cast<VkSemaphore>(semaphore);
    const FileIdentity before = copy.identity();
    if (!before.same(payload_file())) return false;
    if (!table_.import_semaphore_fd(into, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT, copy.fd())) {
        copy.settle_failed_import(before);
        return false;
    }
    static_cast<void>(copy.take());
    return true;
}

const FileIdentity &VulkanMemoryImport::payload_file()
{
    AV_SCOPE("VulkanMemoryImport::payload_file");
    if (payload_file_.known()) return payload_file_;
    const VkExportSemaphoreCreateInfo exportable = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, nullptr,
                                                    VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkSemaphore probe = VK_NULL_HANDLE;
    if (!table_.create_semaphore(&exportable, probe)) return payload_file_;
    int        fd = -1;
    const bool exported = table_.semaphore_fd(probe, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT, fd);
    const OwnedFd payload(fd);
    if (exported) payload_file_ = payload.identity();
    table_.destroy_semaphore(probe);
    return payload_file_;
}

uint32_t VulkanMemoryImport::held() const
{
    AV_SCOPE("VulkanMemoryImport::held");
    return held_;
}

}
