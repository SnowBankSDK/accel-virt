#include "executor/gpu_address_registry.hpp"
#include "executor/vulkan/vulkan_addresses.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::GpuAddressRegistry;
using av::MockPlatform;
using av::VulkanAddresses;

namespace {

constexpr std::uint64_t device = 0x100u;
constexpr std::uint64_t vertices_base = 0x10000u;
constexpr std::uint64_t indices_base = 0x20000u;
constexpr std::uint64_t instances_base = 0x30000u;
constexpr std::uint64_t table_base = 0x40000u;

class Rig {
public:
    Rig() : addresses_(platform_)
    {
        CHECK(addresses_.open_device(device, {}, {}));
        add(1u, vertices_base, 4096u);
        add(2u, indices_base, 4096u);
        add(3u, instances_base, 4096u);
        add(4u, table_base, 4096u);
    }

    VulkanAddresses &addresses() { return addresses_; }

private:
    void add(std::uint64_t buffer, std::uint64_t address, std::uint64_t bytes)
    { CHECK(addresses_.note_buffer(device, buffer, bytes));
      CHECK(addresses_.note_address(device, buffer, address)); }

    MockPlatform    platform_;
    VulkanAddresses addresses_;
};

VkAccelerationStructureGeometryKHR triangles(std::uint64_t vertices, std::uint64_t indices)
{ VkAccelerationStructureGeometryKHR geometry = {};
  geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
  geometry.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
  geometry.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
  geometry.geometry.triangles.vertexData.deviceAddress = vertices;
  geometry.geometry.triangles.vertexStride = 12u;
  geometry.geometry.triangles.maxVertex = 8u;
  geometry.geometry.triangles.indexType = VK_INDEX_TYPE_UINT16;
  geometry.geometry.triangles.indexData.deviceAddress = indices;
  return geometry; }

VkAccelerationStructureGeometryKHR instances(std::uint64_t address)
{ VkAccelerationStructureGeometryKHR geometry = {};
  geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
  geometry.geometry.instances.data.deviceAddress = address;
  return geometry; }

}

TEST(gpu_address_registry, a_range_covers_what_is_inside_it_and_nothing_across_its_end_or_on_another_device)
{ MockPlatform platform;
  GpuAddressRegistry registry(platform);
  CHECK_STATUS(registry.learn(1u, 10u, 0x1000u, 0x100u), av::Status::ok);
  CHECK(registry.covers(1u, 0x1000u, 0x100u));
  CHECK(registry.covers(1u, 0x10FFu, 1u));
  CHECK(!registry.covers(1u, 0x10FFu, 2u));
  CHECK(!registry.covers(1u, 0x1100u, 1u));
  CHECK(!registry.covers(1u, 0xFFFu, 1u));
  CHECK(!registry.covers(2u, 0x1000u, 1u));
  CHECK(!registry.covers(1u, 0x1000u, ~std::uint64_t{0}));
  CHECK_EQ(registry.room_after(1u, 0x1080u), std::uint64_t{0x80u});
  CHECK(registry.invariants_hold()); }

TEST(gpu_address_registry, aliased_ranges_are_all_held_and_each_still_covers_its_own_bytes)
{ MockPlatform platform;
  GpuAddressRegistry registry(platform);
  CHECK_STATUS(registry.learn(1u, 10u, 0x1000u, 0x100u), av::Status::ok);
  CHECK_STATUS(registry.learn(1u, 11u, 0x1000u, 0x100u), av::Status::ok);
  CHECK_STATUS(registry.learn(1u, 12u, 0x1080u, 0x180u), av::Status::ok);
  CHECK_STATUS(registry.learn(2u, 13u, 0x1000u, 0x100u), av::Status::ok);
  CHECK_EQ(registry.count(), 4u);
  CHECK(registry.invariants_hold());
  CHECK(registry.covers(1u, 0x1000u, 0x100u));
  CHECK(registry.covers(1u, 0x1080u, 0x180u));
  CHECK(!registry.covers(1u, 0x1000u, 0x101u));
  CHECK(!registry.covers(1u, 0x1000u, 0x200u));
  CHECK(registry.covers(2u, 0x1080u, 0x80u));
  CHECK(!registry.covers(2u, 0x1100u, 1u));
  CHECK_EQ(registry.room_after(1u, 0x1090u), std::uint64_t{0x170u});
  CHECK_EQ(registry.room_after(2u, 0x1090u), std::uint64_t{0x70u});
  CHECK_EQ(registry.room_after(1u, 0x11FFu), std::uint64_t{1u});
  CHECK_EQ(registry.room_after(1u, 0x1200u), std::uint64_t{0u});
  registry.forget_owner(10u);
  CHECK(registry.covers(1u, 0x1000u, 0x100u));
  registry.forget_owner(11u);
  CHECK(!registry.covers(1u, 0x1000u, 1u));
  CHECK(registry.covers(1u, 0x1080u, 0x180u));
  CHECK(registry.invariants_hold()); }

TEST(gpu_address_registry, a_long_range_is_found_past_the_shorter_ones_that_start_after_it)
{ MockPlatform platform;
  GpuAddressRegistry registry(platform);
  CHECK_STATUS(registry.learn(1u, 10u, 0x1000u, 0x10000u), av::Status::ok);
  CHECK_STATUS(registry.learn(2u, 11u, 0x1100u, 0x10000u), av::Status::ok);
  for (std::uint64_t at = 0u; at < 8u; at++)
      CHECK_STATUS(registry.learn(1u, 20u + at, 0x2000u + at * 0x100u, 0x10u), av::Status::ok);
  CHECK(registry.covers(1u, 0x3000u, 0x100u));
  CHECK(registry.covers(1u, 0x2000u, 0xF000u));
  CHECK(!registry.covers(1u, 0x2000u, 0xF001u));
  CHECK(registry.covers(2u, 0x3000u, 0x100u));
  CHECK(!registry.covers(2u, 0x1000u, 0x10u));
  CHECK_EQ(registry.room_after(1u, 0x2000u), std::uint64_t{0xF000u});
  registry.forget_owner(10u);
  CHECK(!registry.covers(1u, 0x3000u, 0x100u));
  CHECK(registry.covers(1u, 0x2700u, 0x10u));
  CHECK(registry.invariants_hold()); }

TEST(gpu_address_registry, an_owner_learnt_again_keeps_one_range_and_bad_ranges_are_refused)
{ MockPlatform platform;
  GpuAddressRegistry registry(platform);
  CHECK_STATUS(registry.learn(1u, 10u, 0x1000u, 0x100u), av::Status::ok);
  CHECK_STATUS(registry.learn(1u, 10u, 0x1000u, 0x80u), av::Status::ok);
  CHECK_EQ(registry.count(), 1u);
  CHECK(!registry.covers(1u, 0x1080u, 1u));
  CHECK_STATUS(registry.learn(2u, 10u, 0x1000u, 0x100u), av::Status::invalid_state);
  CHECK_STATUS(registry.learn(1u, 14u, 0u, 0x100u), av::Status::invalid_parameter);
  CHECK_STATUS(registry.learn(1u, 14u, 0x5000u, 0u), av::Status::invalid_parameter);
  CHECK_STATUS(registry.learn(1u, 14u, ~std::uint64_t{0}, 0x100u), av::Status::invalid_parameter);
  CHECK_STATUS(registry.learn(2u, 15u, 0x3000u, 0x100u), av::Status::ok);
  registry.forget_device(1u);
  CHECK_EQ(registry.count(), 1u);
  CHECK(registry.covers(2u, 0x3000u, 1u));
  CHECK(!registry.covers(2u, 0x3000u, ~std::uint64_t{0}));
  CHECK(registry.invariants_hold()); }

TEST(vulkan_addresses, a_buffer_aliasing_another_keeps_its_range_after_the_other_is_destroyed)
{ Rig rig;
  CHECK(rig.addresses().note_buffer(device, 5u, 8192u));
  CHECK(rig.addresses().note_address(device, 5u, vertices_base));
  rig.addresses().forget_buffer(1u);
  const VkAccelerationStructureBuildRangeInfoKHR range = {2u, 0u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, triangles(vertices_base, indices_base), range, 2u));
  CHECK(rig.addresses().covers(device, vertices_base, 8192u));
  CHECK_EQ(rig.addresses().room_after(device, vertices_base + 4096u), 4096u);
  rig.addresses().forget_buffer(5u);
  CHECK(!rig.addresses().covers(device, vertices_base, 1u));
  CHECK_EQ(rig.addresses().room_after(device, vertices_base), 0u); }

TEST(vulkan_addresses, a_build_whose_vertices_and_indices_lie_inside_the_device_s_buffers_is_admitted)
{ Rig rig;
  const VkAccelerationStructureBuildRangeInfoKHR range = {2u, 0u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, triangles(vertices_base, indices_base), range, 2u)); }

TEST(vulkan_addresses, a_forged_vertex_index_or_instance_address_is_refused)
{ Rig rig;
  const VkAccelerationStructureBuildRangeInfoKHR range = {2u, 0u, 0u, 0u};
  CHECK(!rig.addresses().geometry_admitted(device, triangles(0xDEAD0000u, indices_base), range, 2u));
  CHECK(!rig.addresses().geometry_admitted(device, triangles(vertices_base, 0xDEAD0000u), range, 2u));
  CHECK(!rig.addresses().geometry_admitted(device, triangles(0u, indices_base), range, 2u));
  CHECK(!rig.addresses().geometry_admitted(device + 1u, triangles(vertices_base, indices_base), range, 2u));
  const VkAccelerationStructureBuildRangeInfoKHR one = {1u, 0u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, instances(instances_base), one, 1u));
  CHECK(!rig.addresses().geometry_admitted(device, instances(0xBAD00000u), one, 1u));
  CHECK(!rig.addresses().geometry_admitted(device, instances(instances_base + 4090u), one, 1u)); }

TEST(vulkan_addresses, a_giant_primitive_count_reads_past_its_buffer_and_is_refused)
{ Rig rig;
  const VkAccelerationStructureBuildRangeInfoKHR giant = {0x7FFFFFFFu, 0u, 0u, 0u};
  CHECK(!rig.addresses().geometry_admitted(device, triangles(vertices_base, indices_base), giant, 0x7FFFFFFFu));
  CHECK(!rig.addresses().geometry_admitted(device, instances(instances_base), giant, 0x7FFFFFFFu));
  VkAccelerationStructureGeometryKHR aabbs = {};
  aabbs.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
  aabbs.geometry.aabbs.data.deviceAddress = vertices_base;
  aabbs.geometry.aabbs.stride = 24u;
  CHECK(!rig.addresses().geometry_admitted(device, aabbs, giant, 0xFFFFFFFFu));
  const VkAccelerationStructureBuildRangeInfoKHR sane = {16u, 0u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, aabbs, sane, 16u));
  VkAccelerationStructureGeometryKHR unknown = {};
  unknown.geometryType = static_cast<VkGeometryTypeKHR>(0x7FFF);
  CHECK(!rig.addresses().geometry_admitted(device, unknown, sane, 1u)); }

TEST(vulkan_addresses, triangles_without_indices_read_three_vertices_a_primitive_from_their_offset_and_first_vertex)
{ Rig rig;
  VkAccelerationStructureGeometryKHR geometry = triangles(vertices_base, 0u);
  geometry.geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
  geometry.geometry.triangles.maxVertex = 1000u;
  const VkAccelerationStructureBuildRangeInfoKHR last = {2u, 4024u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, geometry, last, 2u));
  const VkAccelerationStructureBuildRangeInfoKHR over = {2u, 4028u, 0u, 0u};
  CHECK(!rig.addresses().geometry_admitted(device, geometry, over, 2u));
  const VkAccelerationStructureBuildRangeInfoKHR skipping = {2u, 4u, 335u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, geometry, skipping, 2u));
  const VkAccelerationStructureBuildRangeInfoKHR skipping_over = {2u, 8u, 335u, 0u};
  CHECK(!rig.addresses().geometry_admitted(device, geometry, skipping_over, 2u));
  geometry.geometry.triangles.maxVertex = 2u;
  const VkAccelerationStructureBuildRangeInfoKHR many = {400u, 0u, 0u, 0u};
  CHECK(!rig.addresses().geometry_admitted(device, geometry, many, 400u)); }

TEST(vulkan_addresses, indexed_triangles_read_whole_vertices_up_to_the_highest_one_past_the_first)
{ Rig rig;
  VkAccelerationStructureGeometryKHR geometry = triangles(vertices_base, indices_base);
  geometry.geometry.triangles.vertexStride = 4u;
  geometry.geometry.triangles.maxVertex = 1021u;
  const VkAccelerationStructureBuildRangeInfoKHR range = {2u, 0u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, geometry, range, 2u));
  geometry.geometry.triangles.maxVertex = 1022u;
  CHECK(!rig.addresses().geometry_admitted(device, geometry, range, 2u));
  geometry.geometry.triangles.maxVertex = 1020u;
  const VkAccelerationStructureBuildRangeInfoKHR first = {2u, 0u, 1u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, geometry, first, 2u));
  const VkAccelerationStructureBuildRangeInfoKHR second = {2u, 0u, 2u, 0u};
  CHECK(!rig.addresses().geometry_admitted(device, geometry, second, 2u));
  const VkAccelerationStructureBuildRangeInfoKHR indices_last = {2u, 4084u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, geometry, indices_last, 2u));
  const VkAccelerationStructureBuildRangeInfoKHR indices_over = {2u, 4086u, 0u, 0u};
  CHECK(!rig.addresses().geometry_admitted(device, geometry, indices_over, 2u)); }

TEST(vulkan_addresses, a_vertex_format_the_host_cannot_size_is_refused)
{ Rig rig;
  VkAccelerationStructureGeometryKHR geometry = triangles(vertices_base, indices_base);
  const VkAccelerationStructureBuildRangeInfoKHR range = {2u, 0u, 0u, 0u};
  geometry.geometry.triangles.vertexFormat = VK_FORMAT_UNDEFINED;
  CHECK(!rig.addresses().geometry_admitted(device, geometry, range, 2u));
  geometry.geometry.triangles.vertexFormat = VK_FORMAT_BC1_RGB_UNORM_BLOCK;
  CHECK(!rig.addresses().geometry_admitted(device, geometry, range, 2u));
  geometry.geometry.triangles.vertexFormat = VK_FORMAT_R16G16_SFLOAT;
  CHECK(rig.addresses().geometry_admitted(device, geometry, range, 2u)); }

TEST(vulkan_addresses, aabbs_closer_than_their_size_read_the_last_one_whole_from_their_offset)
{ Rig rig;
  VkAccelerationStructureGeometryKHR aabbs = {};
  aabbs.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
  aabbs.geometry.aabbs.data.deviceAddress = vertices_base;
  aabbs.geometry.aabbs.stride = 8u;
  const VkAccelerationStructureBuildRangeInfoKHR last = {2u, 4064u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, aabbs, last, 2u));
  const VkAccelerationStructureBuildRangeInfoKHR over = {2u, 4072u, 0u, 0u};
  CHECK(!rig.addresses().geometry_admitted(device, aabbs, over, 2u));
  aabbs.geometry.aabbs.stride = 0u;
  const VkAccelerationStructureBuildRangeInfoKHR same = {100u, 4072u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, aabbs, same, 100u)); }

TEST(vulkan_addresses, a_geometry_with_no_primitives_reads_nothing_and_needs_no_address)
{ Rig rig;
  const VkAccelerationStructureBuildRangeInfoKHR none = {0u, 0u, 0u, 0u};
  CHECK(rig.addresses().geometry_admitted(device, triangles(0u, 0u), none, 0u));
  CHECK(rig.addresses().geometry_admitted(device, instances(0u), none, 0u));
  VkAccelerationStructureGeometryKHR aabbs = {};
  aabbs.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
  CHECK(rig.addresses().geometry_admitted(device, aabbs, none, 0u)); }

TEST(vulkan_addresses, a_shader_binding_table_outside_every_buffer_or_a_trace_too_large_is_refused)
{ Rig rig;
  VkStridedDeviceAddressRegionKHR regions[4] = {};
  regions[0] = {table_base, 64u, 64u};
  regions[1] = {table_base + 64u, 64u, 64u};
  CHECK(rig.addresses().trace_admitted(device, regions, 64u, 64u, 1u));
  regions[2] = {0xFFFF0000u, 64u, 64u};
  CHECK(!rig.addresses().trace_admitted(device, regions, 64u, 64u, 1u));
  regions[2] = {table_base + 4090u, 64u, 64u};
  CHECK(!rig.addresses().trace_admitted(device, regions, 64u, 64u, 1u));
  regions[2] = {};
  rig.addresses().forget_device(device);
  VkPhysicalDeviceRayTracingPipelinePropertiesKHR tracing = {};
  tracing.maxRayDispatchInvocationCount = 1000u;
  CHECK(rig.addresses().open_device(device, {}, tracing));
  CHECK(rig.addresses().note_buffer(device, 4u, 4096u));
  CHECK(rig.addresses().note_address(device, 4u, table_base));
  CHECK(rig.addresses().trace_admitted(device, regions, 10u, 10u, 10u));
  CHECK(!rig.addresses().trace_admitted(device, regions, 10u, 10u, 11u));
  CHECK(!rig.addresses().trace_admitted(device, regions, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu));
  regions[3] = {0u, 0u, 8u};
  CHECK(rig.addresses().trace_admitted(device, regions, 1u, 1u, 1u));
  CHECK(rig.addresses().invariants_hold()); }

TEST(vulkan_addresses, each_device_is_held_to_the_limits_its_own_physical_device_reports)
{ MockPlatform    platform;
  VulkanAddresses addresses(platform);
  constexpr std::uint64_t small = 0x100u;
  constexpr std::uint64_t large = 0x200u;
  VkPhysicalDeviceAccelerationStructurePropertiesKHR few = {};
  few.maxGeometryCount = 2u;
  few.maxPrimitiveCount = 30u;
  few.maxInstanceCount = 4u;
  VkPhysicalDeviceRayTracingPipelinePropertiesKHR narrow = {};
  narrow.maxRayDispatchInvocationCount = 64u;
  VkPhysicalDeviceAccelerationStructurePropertiesKHR many = {};
  many.maxGeometryCount = 64u;
  many.maxPrimitiveCount = 3000u;
  many.maxInstanceCount = 400u;
  VkPhysicalDeviceRayTracingPipelinePropertiesKHR wide = {};
  wide.maxRayDispatchInvocationCount = 1u << 20u;
  CHECK(addresses.open_device(small, few, narrow));
  CHECK(addresses.invariants_hold());
  CHECK(addresses.open_device(large, many, wide));
  CHECK(addresses.invariants_hold());
  VulkanAddresses::Limits limits = {};
  CHECK(addresses.limits_of(small, limits));
  CHECK_EQ(limits.geometries_, 2u);
  CHECK_EQ(limits.primitives_, 30u);
  CHECK_EQ(limits.instances_, 4u);
  CHECK_EQ(limits.dispatch_, 64u);
  CHECK(addresses.limits_of(large, limits));
  CHECK_EQ(limits.geometries_, 64u);
  CHECK_EQ(limits.primitives_, 3000u);
  CHECK_EQ(limits.instances_, 400u);
  CHECK_EQ(limits.dispatch_, 1u << 20u);
  const VkStridedDeviceAddressRegionKHR none[4] = {};
  CHECK(addresses.trace_admitted(small, none, 8u, 8u, 1u));
  CHECK(!addresses.trace_admitted(small, none, 8u, 8u, 2u));
  CHECK(addresses.trace_admitted(large, none, 8u, 8u, 2u));
  CHECK(addresses.trace_admitted(large, none, 1024u, 1024u, 1u));
  CHECK(!addresses.trace_admitted(large, none, 1024u, 1024u, 2u)); }

TEST(vulkan_addresses, a_limit_the_driver_leaves_unreported_is_the_most_the_host_takes)
{ MockPlatform    platform;
  VulkanAddresses addresses(platform);
  VkPhysicalDeviceAccelerationStructurePropertiesKHR partial = {};
  partial.maxGeometryCount = 7u;
  CHECK(addresses.open_device(device, partial, {}));
  VulkanAddresses::Limits limits = {};
  CHECK(addresses.limits_of(device, limits));
  CHECK_EQ(limits.geometries_, 7u);
  CHECK_EQ(limits.primitives_, 1u << 24u);
  CHECK_EQ(limits.instances_, 1u << 24u);
  CHECK_EQ(limits.dispatch_, 1u << 30u);
  const VkStridedDeviceAddressRegionKHR none[4] = {};
  CHECK(addresses.trace_admitted(device, none, 1u << 15u, 1u << 15u, 1u));
  CHECK(!addresses.trace_admitted(device, none, 1u << 15u, 1u << 15u, 2u)); }

TEST(vulkan_addresses, a_device_never_opened_or_forgotten_has_no_limits_and_admits_no_trace)
{ MockPlatform    platform;
  VulkanAddresses addresses(platform);
  const VkStridedDeviceAddressRegionKHR none[4] = {};
  VulkanAddresses::Limits limits = {};
  CHECK(!addresses.limits_of(device, limits));
  CHECK(!addresses.trace_admitted(device, none, 1u, 1u, 1u));
  CHECK(!addresses.open_device(0u, {}, {}));
  CHECK(!addresses.limits_of(0u, limits));
  VkPhysicalDeviceRayTracingPipelinePropertiesKHR first = {};
  first.maxRayDispatchInvocationCount = 4u;
  CHECK(addresses.open_device(device, {}, first));
  CHECK(addresses.trace_admitted(device, none, 2u, 2u, 1u));
  VkPhysicalDeviceRayTracingPipelinePropertiesKHR second = {};
  second.maxRayDispatchInvocationCount = 100u;
  CHECK(!addresses.open_device(device, {}, second));
  CHECK(addresses.limits_of(device, limits));
  CHECK_EQ(limits.dispatch_, 4u);
  addresses.forget_device(device);
  CHECK(addresses.invariants_hold());
  CHECK(!addresses.limits_of(device, limits));
  CHECK(!addresses.trace_admitted(device, none, 1u, 1u, 1u));
  CHECK(addresses.open_device(device, {}, second));
  CHECK(addresses.trace_admitted(device, none, 10u, 10u, 1u));
  CHECK(addresses.invariants_hold()); }

TEST(vulkan_addresses, a_descriptor_naming_an_address_outside_every_buffer_is_refused_and_a_null_one_passes)
{ Rig rig;
  VkDescriptorAddressInfoEXT inside = {};
  inside.address = vertices_base;
  inside.range = 256u;
  VkDescriptorAddressInfoEXT outside = inside;
  outside.address = 0xDEAD0000u;
  VkDescriptorAddressInfoEXT too_long = inside;
  too_long.range = 1u << 20u;
  VkDescriptorAddressInfoEXT none = {};
  VkDescriptorGetInfoEXT info = {};
  info.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
  info.data.pUniformBuffer = &inside;
  CHECK(rig.addresses().descriptor_admitted(device, info));
  info.data.pUniformBuffer = &outside;
  CHECK(!rig.addresses().descriptor_admitted(device, info));
  info.data.pUniformBuffer = &too_long;
  CHECK(!rig.addresses().descriptor_admitted(device, info));
  info.data.pUniformBuffer = &none;
  CHECK(rig.addresses().descriptor_admitted(device, info));
  info.type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
  info.data.accelerationStructure = 0xBAD00000u;
  CHECK(!rig.addresses().descriptor_admitted(device, info));
  info.data.accelerationStructure = instances_base;
  CHECK(rig.addresses().descriptor_admitted(device, info));
  info.type = VK_DESCRIPTOR_TYPE_SAMPLER;
  CHECK(rig.addresses().descriptor_admitted(device, info)); }

TEST(vulkan_addresses, destroying_a_buffer_takes_its_address_away_and_a_structure_belongs_to_its_device)
{ Rig rig;
  CHECK(rig.addresses().covers(device, vertices_base, 16u));
  rig.addresses().forget_buffer(1u);
  CHECK(!rig.addresses().covers(device, vertices_base, 16u));
  CHECK(rig.addresses().note_structure(device, 0x77u, 1024u));
  std::uint64_t bytes = 0u;
  CHECK(rig.addresses().structure_bytes(device, 0x77u, bytes));
  CHECK_EQ(bytes, std::uint64_t{1024u});
  CHECK(!rig.addresses().structure_bytes(device + 1u, 0x77u, bytes));
  CHECK(rig.addresses().note_structure(device, 0x78u, 512u));
  rig.addresses().forget_structure(0x78u);
  CHECK(!rig.addresses().structure_bytes(device, 0x78u, bytes));
  CHECK(rig.addresses().structure_bytes(device, 0x77u, bytes));
  rig.addresses().forget_device(device);
  CHECK(!rig.addresses().structure_bytes(device, 0x77u, bytes));
  CHECK_EQ(rig.addresses().ranges(), 0u);
  CHECK(rig.addresses().invariants_hold()); }

TEST(vulkan_addresses, generated_commands_are_admitted_only_with_every_address_inside_a_buffer_of_the_device)
{ Rig rig;
  VkGeneratedCommandsInfoEXT info = {};
  info.indirectAddress = vertices_base;
  info.indirectAddressSize = 64u;
  info.maxSequenceCount = 4u;
  CHECK(rig.addresses().generated_admitted(device, info));
  CHECK(!rig.addresses().generated_admitted(device + 1u, info));
  VkGeneratedCommandsInfoEXT none = info;
  none.maxSequenceCount = 0u;
  CHECK(!rig.addresses().generated_admitted(device, none));
  VkGeneratedCommandsInfoEXT empty = info;
  empty.indirectAddressSize = 0u;
  CHECK(!rig.addresses().generated_admitted(device, empty));
  VkGeneratedCommandsInfoEXT outside = info;
  outside.indirectAddress = 0xDEAD0000u;
  CHECK(!rig.addresses().generated_admitted(device, outside));
  VkGeneratedCommandsInfoEXT long_read = info;
  long_read.indirectAddressSize = 1u << 20u;
  CHECK(!rig.addresses().generated_admitted(device, long_read));
  VkGeneratedCommandsInfoEXT preprocessed = info;
  preprocessed.preprocessAddress = vertices_base;
  preprocessed.preprocessSize = 32u;
  CHECK(rig.addresses().generated_admitted(device, preprocessed));
  preprocessed.preprocessSize = 0u;
  CHECK(!rig.addresses().generated_admitted(device, preprocessed));
  preprocessed.preprocessAddress = 0xDEAD0000u;
  preprocessed.preprocessSize = 32u;
  CHECK(!rig.addresses().generated_admitted(device, preprocessed));
  VkGeneratedCommandsInfoEXT counted = info;
  counted.sequenceCountAddress = vertices_base;
  CHECK(rig.addresses().generated_admitted(device, counted));
  counted.sequenceCountAddress = 0xDEAD0000u;
  CHECK(!rig.addresses().generated_admitted(device, counted)); }

TEST(vulkan_addresses, a_range_starts_inside_its_buffer_and_ends_inside_it_or_runs_to_its_end)
{ Rig rig;
  const VulkanAddresses &held = rig.addresses();
  CHECK(held.range_held(1u, 0u, 4096u));
  CHECK(held.range_held(1u, 4095u, VK_WHOLE_SIZE));
  CHECK(!held.range_held(1u, 4096u, VK_WHOLE_SIZE));
  CHECK(!held.range_held(1u, 8192u, VK_WHOLE_SIZE));
  CHECK(!held.range_held(1u, 4000u, 97u));
  CHECK(!held.range_held(1u, 8u, ~std::uint64_t{0} - 4u));
  CHECK(!held.range_held(99u, 0u, 1u));
  std::uint64_t room = 7u;
  CHECK(held.room_in(1u, 4000u, room));
  CHECK_EQ(room, 96u);
  CHECK(!held.room_in(1u, 4096u, room));
  CHECK_EQ(room, 0u); }

TEST(vulkan_addresses, records_lie_stride_apart_and_none_read_nothing_from_a_known_buffer)
{ Rig rig;
  const VulkanAddresses &held = rig.addresses();
  CHECK(held.records_held(1u, 0u, 256u, 16u, 16u));
  CHECK(!held.records_held(1u, 0u, 257u, 16u, 16u));
  CHECK(held.records_held(1u, 4076u, 1u, 0xFFFFFFFFu, 20u));
  CHECK(!held.records_held(1u, std::uint64_t{1} << 40, 1u, 0u, 16u));
  CHECK(held.records_held(1u, std::uint64_t{1} << 40, 0u, 16u, 16u));
  CHECK(!held.records_held(99u, 0u, 0u, 16u, 16u));
  CHECK(!held.records_held(1u, 0u, 1u, 0u, VK_WHOLE_SIZE));
  CHECK(!held.records_held(1u, 0u, 0xFFFFFFFFu, ~std::uint64_t{0} / 2u, 16u));
  rig.addresses().forget_buffer(1u);
  CHECK(!held.records_held(1u, 0u, 1u, 0u, 4u)); }

TEST(vulkan_addresses, a_buffer_made_without_address_use_bounds_its_ranges_but_never_learns_an_address)
{ Rig rig;
  CHECK(rig.addresses().note_extent(device, 9u, 256u));
  CHECK(rig.addresses().range_held(9u, 128u, 128u));
  CHECK(!rig.addresses().range_held(9u, 128u, 129u));
  CHECK(!rig.addresses().note_address(device, 9u, 0x90000u));
  CHECK(!rig.addresses().covers(device, 0x90000u, 4u));
  CHECK(!rig.addresses().note_extent(device, 0u, 256u));
  CHECK(rig.addresses().note_buffer(device, 9u, 256u));
  CHECK(rig.addresses().note_address(device, 9u, 0x90000u));
  CHECK(rig.addresses().covers(device, 0x90000u, 256u));
  CHECK(rig.addresses().invariants_hold()); }
