#include "executor/vulkan/vulkan_addresses.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/generated/vulkan/vk_format_layout.h"

namespace av {

namespace {

uint64_t index_bytes(VkIndexType type)
{
    AV_SCOPE("index_bytes");
    switch (type) {
    case VK_INDEX_TYPE_UINT16: return 2u;
    case VK_INDEX_TYPE_UINT32: return 4u;
    case VK_INDEX_TYPE_UINT8: return 1u;
    default: return 0u;
    }
}

bool multiplied(uint64_t first, uint64_t second, uint64_t &out)
{
    AV_SCOPE("multiplied");
    return !__builtin_mul_overflow(first, second, &out);
}

bool added(uint64_t first, uint64_t second, uint64_t &out)
{
    AV_SCOPE("added");
    return !__builtin_add_overflow(first, second, &out);
}

constexpr uint64_t most_primitives = 1u << 24u;
constexpr uint64_t most_geometries = 1u << 12u;
constexpr uint64_t most_instances = 1u << 24u;
constexpr uint64_t most_invocations = 1u << 30u;

uint64_t reported_or(uint64_t reported, uint64_t most)
{
    AV_SCOPE("reported_or");
    return reported != 0u ? reported : most;
}

uint64_t vertex_bytes(VkFormat format)
{
    AV_SCOPE("vertex_bytes");
    vkproto::FormatLayout layout = {};
    if (!vkproto::format_layout(format, VK_IMAGE_ASPECT_COLOR_BIT, layout) || layout.block_width != 1u ||
        layout.block_height != 1u)
        return 0u;
    return layout.block_bytes;
}

// The bytes count elements of each bytes take when they start stride apart: the last one starts (count - 1) strides
// in and is read whole, so a stride shorter than the element still reads every byte of the last element.
bool strided(uint64_t count, uint64_t stride, uint64_t each, uint64_t &out)
{
    AV_SCOPE("strided");
    if (count == 0u) {
        out = 0u;
        return true;
    }
    return multiplied(count - 1u, stride, out) && added(out, each, out);
}

}

VulkanAddresses::VulkanAddresses(BlockSource &blocks)
    : registry_(blocks), buffers_(blocks, Pool::paged), structures_(blocks, Pool::paged), devices_(blocks, Pool::paged)
{
    AV_SCOPE("VulkanAddresses::VulkanAddresses");
}

// A device is held to the limits its own physical device reports, from its creation until it is forgotten; a limit
// the driver leaves unreported is the most the host takes.
bool VulkanAddresses::open_device(uint64_t device, const VkPhysicalDeviceAccelerationStructurePropertiesKHR &structures,
                                  const VkPhysicalDeviceRayTracingPipelinePropertiesKHR &tracing)
{
    AV_SCOPE("VulkanAddresses::open_device");
    if (device == 0u) return false;
    const Limits limits{reported_or(structures.maxPrimitiveCount, most_primitives),
                        reported_or(structures.maxGeometryCount, most_geometries),
                        reported_or(structures.maxInstanceCount, most_instances),
                        reported_or(tracing.maxRayDispatchInvocationCount, most_invocations)};
    uint32_t slot = 0u;
    return devices_.insert(device, limits, slot) == Status::ok;
}

bool VulkanAddresses::limits_of(uint64_t device, Limits &limits) const
{
    AV_SCOPE("VulkanAddresses::limits_of");
    const Limits *const known = devices_.find(device);
    if (known == nullptr) return false;
    limits = *known;
    return true;
}

bool VulkanAddresses::note_buffer(uint64_t device, uint64_t buffer, uint64_t bytes)
{
    AV_SCOPE("VulkanAddresses::note_buffer");
    return keep(buffer, Buffer{device, bytes, true});
}

// A buffer made without address use still bounds every range a command names in it, but it has no device address,
// so none is ever learned for it.
bool VulkanAddresses::note_extent(uint64_t device, uint64_t buffer, uint64_t bytes)
{
    AV_SCOPE("VulkanAddresses::note_extent");
    return keep(buffer, Buffer{device, bytes, false});
}

bool VulkanAddresses::keep(uint64_t buffer, const Buffer &row)
{
    AV_SCOPE("VulkanAddresses::keep");
    if (buffer == 0u) return false;
    Buffer *const known = buffers_.find(buffer);
    if (known != nullptr) {
        *known = row;
        return true;
    }
    uint32_t slot = 0u;
    return buffers_.insert(buffer, row, slot) == Status::ok;
}

bool VulkanAddresses::note_address(uint64_t device, uint64_t buffer, uint64_t address)
{
    AV_SCOPE("VulkanAddresses::note_address");
    const Buffer *const known = buffers_.find(buffer);
    if (known == nullptr || known->device_ != device || !known->addressed_ || address == 0u) return false;
    return registry_.learn(device, buffer, address, known->bytes_) == Status::ok;
}

void VulkanAddresses::forget_buffer(uint64_t buffer)
{
    AV_SCOPE("VulkanAddresses::forget_buffer");
    if (!buffers_.erase(buffer)) return;
    registry_.forget_owner(buffer);
}

bool VulkanAddresses::buffer_bytes(uint64_t device, uint64_t buffer, uint64_t &bytes) const
{
    AV_SCOPE("VulkanAddresses::buffer_bytes");
    const Buffer *const known = buffers_.find(buffer);
    if (known == nullptr || known->device_ != device) return false;
    bytes = known->bytes_;
    return true;
}

bool VulkanAddresses::room_in(uint64_t buffer, uint64_t offset, uint64_t &room) const
{
    AV_SCOPE("VulkanAddresses::room_in");
    room = 0u;
    const Buffer *const known = buffers_.find(buffer);
    if (known == nullptr || offset >= known->bytes_) return false;
    room = known->bytes_ - offset;
    return true;
}

// A range starts inside its buffer and ends inside it, or is VK_WHOLE_SIZE and runs to the buffer's end.
bool VulkanAddresses::range_held(uint64_t buffer, uint64_t offset, uint64_t bytes) const
{
    AV_SCOPE("VulkanAddresses::range_held");
    uint64_t room = 0u;
    return room_in(buffer, offset, room) && (bytes == VK_WHOLE_SIZE || bytes <= room);
}

// count records of each bytes, stride apart from offset; no records read nothing, wherever the offset points.
bool VulkanAddresses::records_held(uint64_t buffer, uint64_t offset, uint64_t count, uint64_t stride, uint64_t each) const
{
    AV_SCOPE("VulkanAddresses::records_held");
    if (count == 0u) return buffers_.find(buffer) != nullptr;
    uint64_t bytes = 0u;
    return strided(count, stride, each, bytes) && bytes != VK_WHOLE_SIZE && range_held(buffer, offset, bytes);
}

bool VulkanAddresses::note_structure(uint64_t device, uint64_t structure, uint64_t bytes)
{
    AV_SCOPE("VulkanAddresses::note_structure");
    if (structure == 0u) return false;
    const Structure row{device, bytes};
    Structure *const known = structures_.find(structure);
    if (known != nullptr) {
        *known = row;
        return true;
    }
    uint32_t slot = 0u;
    return structures_.insert(structure, row, slot) == Status::ok;
}

void VulkanAddresses::forget_structure(uint64_t structure)
{
    AV_SCOPE("VulkanAddresses::forget_structure");
    static_cast<void>(structures_.erase(structure));
}

bool VulkanAddresses::structure_bytes(uint64_t device, uint64_t structure, uint64_t &bytes) const
{
    AV_SCOPE("VulkanAddresses::structure_bytes");
    const Structure *const known = structures_.find(structure);
    if (known == nullptr || known->device_ != device) return false;
    bytes = known->bytes_;
    return true;
}

void VulkanAddresses::forget_device(uint64_t device)
{
    AV_SCOPE("VulkanAddresses::forget_device");
    registry_.forget_device(device);
    static_cast<void>(devices_.erase(device));
    buffers_.erase_if([device](uint64_t, Buffer &row) { return row.device_ == device; });
    structures_.erase_if([device](uint64_t, Structure &row) { return row.device_ == device; });
}

bool VulkanAddresses::covers(uint64_t device, uint64_t address, uint64_t bytes) const
{
    AV_SCOPE("VulkanAddresses::covers");
    return registry_.covers(device, address, bytes);
}

uint64_t VulkanAddresses::room_after(uint64_t device, uint64_t address) const
{
    AV_SCOPE("VulkanAddresses::room_after");
    return registry_.room_after(device, address);
}

bool VulkanAddresses::region_admitted(uint64_t device, const VkStridedDeviceAddressRegionKHR &region) const
{
    AV_SCOPE("VulkanAddresses::region_admitted");
    if (region.deviceAddress == 0u) return region.size == 0u;
    return region.size != 0u && covers(device, region.deviceAddress, region.size);
}

bool VulkanAddresses::trace_admitted(uint64_t device, const VkStridedDeviceAddressRegionKHR *regions, uint32_t width,
                                     uint32_t height, uint32_t depth) const
{
    AV_SCOPE("VulkanAddresses::trace_admitted");
    Limits limits = {};
    if (!limits_of(device, limits)) return false;
    for (uint32_t at = 0u; at < 4u; at++)
        if (regions[at].deviceAddress != 0u && !region_admitted(device, regions[at])) return false;
    uint64_t invocations = 0u;
    return multiplied(width, height, invocations) && multiplied(invocations, depth, invocations) &&
           invocations <= limits.dispatch_;
}

// The ranges are the ones VkAccelerationStructureBuildRangeInfoKHR names: a geometry with no primitives reads nothing;
// triangles without indices read primitives x 3 vertices from vertexData + primitiveOffset + firstVertex x vertexStride;
// indexed triangles read primitives x 3 indices from indexData + primitiveOffset and vertices up to maxVertex from
// vertexData + firstVertex x vertexStride; AABBs and instances are read from data + primitiveOffset. The values of the
// indices, and the instances an array of pointers points to, are GPU data the host never sees.
bool VulkanAddresses::geometry_admitted(uint64_t device, const VkAccelerationStructureGeometryKHR &geometry,
                                        const VkAccelerationStructureBuildRangeInfoKHR &range,
                                        uint32_t primitives) const
{
    AV_SCOPE("VulkanAddresses::geometry_admitted");
    uint64_t bytes = 0u;
    uint64_t start = 0u;
    switch (geometry.geometryType) {
    case VK_GEOMETRY_TYPE_TRIANGLES_KHR: {
        if (primitives == 0u) return true;
        const VkAccelerationStructureGeometryTrianglesDataKHR &data = geometry.geometry.triangles;
        const uint64_t vertex = vertex_bytes(data.vertexFormat);
        uint64_t       corners = 0u;
        uint64_t       skipped = 0u;
        if (vertex == 0u || data.vertexData.deviceAddress == 0u || !multiplied(primitives, 3u, corners) ||
            !multiplied(range.firstVertex, data.vertexStride, skipped) ||
            !added(data.vertexData.deviceAddress, skipped, start))
            return false;
        if (data.indexType == VK_INDEX_TYPE_NONE_KHR) {
            if (!added(start, range.primitiveOffset, start) || !strided(corners, data.vertexStride, vertex, bytes) ||
                !covers(device, start, bytes))
                return false;
        } else {
            const uint64_t size = index_bytes(data.indexType);
            uint64_t       indices = 0u;
            if (size == 0u || data.indexData.deviceAddress == 0u ||
                !strided(uint64_t{data.maxVertex} + 1u, data.vertexStride, vertex, bytes) ||
                !covers(device, start, bytes) || !multiplied(corners, size, bytes) ||
                !added(data.indexData.deviceAddress, range.primitiveOffset, indices) || !covers(device, indices, bytes))
                return false;
        }
        if (data.transformData.deviceAddress == 0u) return true;
        return added(data.transformData.deviceAddress, range.transformOffset, start) &&
               covers(device, start, sizeof(VkTransformMatrixKHR));
    }
    case VK_GEOMETRY_TYPE_AABBS_KHR: {
        if (primitives == 0u) return true;
        const VkAccelerationStructureGeometryAabbsDataKHR &data = geometry.geometry.aabbs;
        if (data.data.deviceAddress == 0u || !strided(primitives, data.stride, sizeof(VkAabbPositionsKHR), bytes) ||
            !added(data.data.deviceAddress, range.primitiveOffset, start))
            return false;
        return covers(device, start, bytes);
    }
    case VK_GEOMETRY_TYPE_INSTANCES_KHR: {
        if (primitives == 0u) return true;
        const VkAccelerationStructureGeometryInstancesDataKHR &data = geometry.geometry.instances;
        const uint64_t each = data.arrayOfPointers != VK_FALSE ? sizeof(VkDeviceAddress)
                                                             : sizeof(VkAccelerationStructureInstanceKHR);
        if (!multiplied(uint64_t{primitives}, each, bytes) || data.data.deviceAddress == 0u ||
            !added(data.data.deviceAddress, range.primitiveOffset, start))
            return false;
        return covers(device, start, bytes);
    }
    default: return false;
    }
}

bool VulkanAddresses::address_info_admitted(uint64_t device, const VkDescriptorAddressInfoEXT *info) const
{
    AV_SCOPE("VulkanAddresses::address_info_admitted");
    if (info == nullptr || info->address == 0u) return true;
    return covers(device, info->address, info->range);
}

bool VulkanAddresses::descriptor_admitted(uint64_t device, const VkDescriptorGetInfoEXT &info) const
{
    AV_SCOPE("VulkanAddresses::descriptor_admitted");
    switch (info.type) {
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: return address_info_admitted(device, info.data.pUniformBuffer);
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: return address_info_admitted(device, info.data.pStorageBuffer);
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER: return address_info_admitted(device, info.data.pUniformTexelBuffer);
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: return address_info_admitted(device, info.data.pStorageTexelBuffer);
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
        return info.data.accelerationStructure == 0u || covers(device, info.data.accelerationStructure, 1u);
    default: return true;
    }
}

bool VulkanAddresses::generated_admitted(uint64_t device, const VkGeneratedCommandsInfoEXT &info) const
{
    AV_SCOPE("VulkanAddresses::generated_admitted");
    if (info.maxSequenceCount == 0u) return false;
    if (info.indirectAddressSize == 0u || !covers(device, info.indirectAddress, info.indirectAddressSize)) return false;
    if (info.preprocessAddress != 0u && (info.preprocessSize == 0u || !covers(device, info.preprocessAddress, info.preprocessSize)))
        return false;
    if (info.sequenceCountAddress != 0u && !covers(device, info.sequenceCountAddress, sizeof(uint32_t))) return false;
    return true;
}

uint32_t VulkanAddresses::ranges() const
{
    AV_SCOPE("VulkanAddresses::ranges");
    return registry_.count();
}

bool VulkanAddresses::invariants_hold() const
{
    AV_SCOPE("VulkanAddresses::invariants_hold");
    return registry_.invariants_hold() && buffers_.invariants_hold() && structures_.invariants_hold() &&
           devices_.invariants_hold();
}

}
