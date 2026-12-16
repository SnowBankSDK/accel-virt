#ifndef AV_ICD_DEVICE_MEMORY_HPP
#define AV_ICD_DEVICE_MEMORY_HPP

#include "core/support/status.hpp"
#include "icd/vulkan/memory_type_table.hpp"
#include "icd/vulkan/spare_memory.hpp"
#include "proto/submission/blob_role.hpp"

#include <stdint.h>

#include <vulkan/vulkan_core.h>

namespace av {
class HostAllocation;
class Kmt;
class DriverLog;
class StateWriter;
}

namespace av::vkproto {
class HandleTranslation;
}

namespace av::icd {

class Connection;
struct DeviceMemoryProbe;

class DeviceMemory {
public:
    DeviceMemory(Kmt &kmt, Connection &connection, vkproto::HandleTranslation &handles, DriverLog &log);
    DeviceMemory(const DeviceMemory &) = delete;
    DeviceMemory &operator=(const DeviceMemory &) = delete;

    VkResult allocate(VkPhysicalDevice physical, VkDevice device, const VkMemoryAllocateInfo &info,
                      const VkAllocationCallbacks *allocator, VkDeviceMemory &memory);
    VkResult host_pointer_types(VkPhysicalDevice physical, VkExternalMemoryHandleTypeFlagBits type,
                                const void *pointer, uint32_t &types);
    void     free(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *allocator);
    VkResult map(VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags,
                 void *&data) const;
    [[nodiscard]] Status release_all();
    void                 enable_placement();

    void report(StateWriter &writer) const;

    bool invariants_hold() const;

private:
    static constexpr uintptr_t host_pointer_alignment = 4096u;

    VkResult           lend(VkDevice device, const VkMemoryAllocateInfo &info,
                            const VkImportMemoryHostPointerInfoEXT &import, VkDeviceMemory &memory);
    BlobRole           owned_by(VkDevice device) const;
    VkResult           place(VkDevice device, const VkMemoryAllocateInfo &info, const VkAllocationCallbacks *allocator,
                             VkDeviceMemory &memory);
    VkResult           allocate_leased(VkDevice device, const VkMemoryAllocateInfo &info,
                                       const VkAllocationCallbacks *allocator, VkDeviceMemory &memory);
    VkResult           refusal(Status refused) const;
    [[nodiscard]] bool learn(VkPhysicalDevice physical);
    VkResult           refusal() const;
    HostAllocation    *find(VkDeviceMemory memory) const;
    Status             open(const VkMemoryAllocateInfo &info, VkDevice device, HostAllocation *&made);
    bool               keep(HostAllocation &freed);
    bool               give_back_spares();
    Status             close(HostAllocation &block);

    Connection     &connection_;
    vkproto::HandleTranslation &handles_;
    DriverLog      &lines_;
    MemoryTypeTable types_;
    bool            learnt_;
    bool            placing_;
    SpareMemory     spares_;

    friend struct DeviceMemoryProbe;
};

}

#endif
