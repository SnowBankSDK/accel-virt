#ifndef AV_VULKAN_MEMORY_IMPORT_HPP
#define AV_VULKAN_MEMORY_IMPORT_HPP

#include <stdint.h>
#include <vulkan/vulkan_core.h>

namespace av {

class OwnedFd;
class SharedPayload;
class VulkanDeviceTable;

class VulkanMemoryImport {
public:
    explicit VulkanMemoryImport(const VulkanDeviceTable &table);
    VulkanMemoryImport(const VulkanMemoryImport &) = delete;
    VulkanMemoryImport &operator=(const VulkanMemoryImport &) = delete;

    bool               imports() const;
    void               release(uint64_t memory);
    uint32_t           dmabuf_types(int fd) const;
    uint32_t           import_type(uint32_t allowed) const;
    uint32_t           admitted(int fd, uint32_t allowed) const;
    bool               exported_here(int fd) const;
    [[nodiscard]] bool import_dmabuf(OwnedFd &descriptor, uint64_t size, uint32_t memory_type, uint64_t &memory);
    VkExternalMemoryHandleTypeFlags buffer_external_types(const VkBufferCreateInfo &create,
                                                          VkExternalMemoryHandleTypeFlagBits type) const;
    VkExternalMemoryHandleTypeFlags image_external_types(const VkImageCreateInfo &create,
                                                         VkExternalMemoryHandleTypeFlagBits type) const;

    [[nodiscard]] bool export_memory(uint64_t memory, OwnedFd &descriptor);
    [[nodiscard]] bool share_memory(uint64_t memory, SharedPayload &payload);
    [[nodiscard]] bool export_semaphore(uint64_t semaphore, SharedPayload &payload);
    [[nodiscard]] bool import_shared_memory(int fd, uint64_t size, uint32_t memory_type, uint64_t &memory,
                                            uint64_t &bytes);
    [[nodiscard]] bool import_dedicated(int fd, uint64_t size, uint32_t memory_type, uint64_t image, uint64_t &memory);
    void               destroy_semaphore(uint64_t semaphore);
    [[nodiscard]] bool import_semaphore_payload(const SharedPayload &payload, uint64_t semaphore);

    uint32_t held() const;

private:
    const VulkanDeviceTable &table_;
    uint32_t                 held_;
};

}

#endif
