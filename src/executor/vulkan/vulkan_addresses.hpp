#ifndef AV_VULKAN_ADDRESSES_HPP
#define AV_VULKAN_ADDRESSES_HPP

#include "core/support/keyed_slots.hpp"
#include "executor/gpu_address_registry.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

class VulkanAddresses {
public:
    struct Limits {
        uint64_t primitives_;
        uint64_t geometries_;
        uint64_t instances_;
        uint64_t dispatch_;
    };

    explicit VulkanAddresses(BlockSource &blocks);
    VulkanAddresses(const VulkanAddresses &) = delete;
    VulkanAddresses &operator=(const VulkanAddresses &) = delete;

    [[nodiscard]] bool open_device(uint64_t device, const VkPhysicalDeviceAccelerationStructurePropertiesKHR &structures,
                                   const VkPhysicalDeviceRayTracingPipelinePropertiesKHR &tracing);
    bool               limits_of(uint64_t device, Limits &limits) const;

    [[nodiscard]] bool note_buffer(uint64_t device, uint64_t buffer, uint64_t bytes);
    [[nodiscard]] bool note_extent(uint64_t device, uint64_t buffer, uint64_t bytes);
    [[nodiscard]] bool note_address(uint64_t device, uint64_t buffer, uint64_t address);
    void               forget_buffer(uint64_t buffer);
    bool               buffer_bytes(uint64_t device, uint64_t buffer, uint64_t &bytes) const;
    bool               room_in(uint64_t buffer, uint64_t offset, uint64_t &room) const;
    bool               range_held(uint64_t buffer, uint64_t offset, uint64_t bytes) const;
    bool               records_held(uint64_t buffer, uint64_t offset, uint64_t count, uint64_t stride, uint64_t each) const;
    [[nodiscard]] bool note_structure(uint64_t device, uint64_t structure, uint64_t bytes);
    void               forget_structure(uint64_t structure);
    bool               structure_bytes(uint64_t device, uint64_t structure, uint64_t &bytes) const;
    void               forget_device(uint64_t device);

    bool covers(uint64_t device, uint64_t address, uint64_t bytes) const;
    uint64_t room_after(uint64_t device, uint64_t address) const;
    bool trace_admitted(uint64_t device, const VkStridedDeviceAddressRegionKHR *regions, uint32_t width,
                        uint32_t height, uint32_t depth) const;
    bool geometry_admitted(uint64_t device, const VkAccelerationStructureGeometryKHR &geometry,
                           const VkAccelerationStructureBuildRangeInfoKHR &range, uint32_t primitives) const;
    bool descriptor_admitted(uint64_t device, const VkDescriptorGetInfoEXT &info) const;
    bool generated_admitted(uint64_t device, const VkGeneratedCommandsInfoEXT &info) const;

    uint32_t ranges() const;
    bool     invariants_hold() const;

private:
    bool region_admitted(uint64_t device, const VkStridedDeviceAddressRegionKHR &region) const;
    bool address_info_admitted(uint64_t device, const VkDescriptorAddressInfoEXT *info) const;

    struct Buffer {
        uint64_t device_;
        uint64_t bytes_;
        bool     addressed_;
    };

    [[nodiscard]] bool keep(uint64_t buffer, const Buffer &row);

    struct Structure {
        uint64_t device_;
        uint64_t bytes_;
    };

    GpuAddressRegistry              registry_;
    KeyedSlots<uint64_t, Buffer>    buffers_;
    KeyedSlots<uint64_t, Structure> structures_;
    KeyedSlots<uint64_t, Limits>    devices_;
};

}

#endif
