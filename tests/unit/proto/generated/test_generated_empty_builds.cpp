#include "harness/framework/test_registry.hpp"
#include "harness/transport/mock_transport.hpp"
#include "proto/wire/wire_arena.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"
#include "proto/generated/vulkan/vk_default_dispatch.h"
#include "proto/generated/vulkan/vk_dispatch_client.h"
#include "proto/generated/vulkan/vk_dispatch_server.h"
#include "proto/generated/vulkan/vk_handle_translation.h"
#include "proto/generated/vulkan/vk_protocol_ids.h"

#include <cstdint>

using av::MockTransport;
using av::WireArena;
using av::WireReader;
using av::WireWriter;
namespace vkproto = av::vkproto;

namespace {

class CapturingHost final : public vkproto::DefaultServerDispatch {
public:
    VkResult on_vkBuildAccelerationStructuresKHR(VkDevice, VkDeferredOperationKHR, uint32_t count,
                                                 const VkAccelerationStructureBuildGeometryInfoKHR *infos,
                                                 const VkAccelerationStructureBuildRangeInfoKHR **ranges) override
    {
        host_builds++;
        take(count, infos, ranges);
        return VK_SUCCESS;
    }
    void on_vkCmdBuildAccelerationStructuresKHR(VkCommandBuffer, uint32_t count,
                                                const VkAccelerationStructureBuildGeometryInfoKHR *infos,
                                                const VkAccelerationStructureBuildRangeInfoKHR **ranges) override
    {
        recorded_builds++;
        take(count, infos, ranges);
    }
    void on_vkCmdBuildAccelerationStructuresIndirectKHR(VkCommandBuffer, uint32_t count,
                                                        const VkAccelerationStructureBuildGeometryInfoKHR *infos,
                                                        const VkDeviceAddress *addresses, const uint32_t *strides,
                                                        const uint32_t **maxima) override
    {
        indirect_builds++;
        built = count;
        for (uint32_t at = 0u; at < count && at < 2u; at++) {
            geometries[at] = infos[at].geometryCount;
            indirect_address = addresses[at];
            indirect_stride = strides[at];
            if (infos[at].geometryCount != 0u) first_primitives[at] = maxima[at][0];
        }
    }

    void take(uint32_t count, const VkAccelerationStructureBuildGeometryInfoKHR *infos,
              const VkAccelerationStructureBuildRangeInfoKHR **ranges)
    {
        built = count;
        for (uint32_t at = 0u; at < count && at < 2u; at++) {
            geometries[at] = infos[at].geometryCount;
            if (infos[at].geometryCount != 0u) first_primitives[at] = ranges[at][0].primitiveCount;
        }
    }

    uint32_t        host_builds = 0u;
    uint32_t        recorded_builds = 0u;
    uint32_t        indirect_builds = 0u;
    uint32_t        built = 0u;
    uint32_t        geometries[2] = {~0u, ~0u};
    uint32_t        first_primitives[2] = {};
    VkDeviceAddress indirect_address = 0u;
    uint32_t        indirect_stride = 0u;
};

VkAccelerationStructureBuildGeometryInfoKHR bottom_level(std::uintptr_t destination, uint32_t geometry_count,
                                                         const VkAccelerationStructureGeometryKHR *geometries)
{
    VkAccelerationStructureBuildGeometryInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.dstAccelerationStructure = reinterpret_cast<VkAccelerationStructureKHR>(destination);
    info.geometryCount = geometry_count;
    info.pGeometries = geometries;
    info.scratchData.deviceAddress = 0x10000u;
    return info;
}

bool replay(MockTransport &transport, uint32_t command, CapturingHost &host)
{
    uint8_t    block[4096];
    WireArena  arena(block, sizeof block);
    uint8_t    answer[16] = {};
    WireWriter reply(answer, sizeof answer);
    WireReader payload(transport.last_payload(), transport.last_length());
    return vkproto::dispatch_command(host, command, payload, reply, arena);
}

}

TEST(generated_empty_builds, one_empty_bottom_level_build_is_decoded)
{ MockTransport transport;
  vkproto::HandleIdentity handles;
  const VkAccelerationStructureBuildGeometryInfoKHR info = bottom_level(0x77u, 0u, nullptr);
  const VkAccelerationStructureBuildRangeInfoKHR   *ranges[1] = {nullptr};
  vkproto::av_vkCmdBuildAccelerationStructuresKHR(transport, handles, reinterpret_cast<VkCommandBuffer>(0x1234u), 1u,
                                                  &info, ranges);
  CHECK_EQ(transport.last_command(), static_cast<uint32_t>(vkproto::kCmd_vkCmdBuildAccelerationStructuresKHR));
  CapturingHost host;
  CHECK(replay(transport, vkproto::kCmd_vkCmdBuildAccelerationStructuresKHR, host));
  CHECK_EQ(host.recorded_builds, 1u);
  CHECK_EQ(host.built, 1u);
  CHECK_EQ(host.geometries[0], 0u); }

TEST(generated_empty_builds, two_empty_bottom_level_builds_are_decoded)
{ MockTransport transport;
  vkproto::HandleIdentity handles;
  const VkAccelerationStructureBuildGeometryInfoKHR infos[2] = {bottom_level(0x77u, 0u, nullptr),
                                                                bottom_level(0x78u, 0u, nullptr)};
  const VkAccelerationStructureBuildRangeInfoKHR   *ranges[2] = {nullptr, nullptr};
  vkproto::av_vkCmdBuildAccelerationStructuresKHR(transport, handles, reinterpret_cast<VkCommandBuffer>(0x1234u), 2u,
                                                  infos, ranges);
  CapturingHost host;
  CHECK(replay(transport, vkproto::kCmd_vkCmdBuildAccelerationStructuresKHR, host));
  CHECK_EQ(host.recorded_builds, 1u);
  CHECK_EQ(host.built, 2u);
  CHECK_EQ(host.geometries[0], 0u);
  CHECK_EQ(host.geometries[1], 0u); }

TEST(generated_empty_builds, an_empty_build_before_a_full_one_leaves_the_full_one_its_ranges)
{ MockTransport transport;
  vkproto::HandleIdentity handles;
  VkAccelerationStructureGeometryKHR geometry = {};
  geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  geometry.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
  geometry.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
  geometry.geometry.aabbs.data.deviceAddress = 0x20000u;
  geometry.geometry.aabbs.stride = 24u;
  const VkAccelerationStructureBuildGeometryInfoKHR infos[2] = {bottom_level(0x77u, 0u, nullptr),
                                                                bottom_level(0x78u, 1u, &geometry)};
  const VkAccelerationStructureBuildRangeInfoKHR    range = {37u, 0u, 0u, 0u};
  const VkAccelerationStructureBuildRangeInfoKHR   *ranges[2] = {nullptr, &range};
  vkproto::av_vkCmdBuildAccelerationStructuresKHR(transport, handles, reinterpret_cast<VkCommandBuffer>(0x1234u), 2u,
                                                  infos, ranges);
  CapturingHost host;
  CHECK(replay(transport, vkproto::kCmd_vkCmdBuildAccelerationStructuresKHR, host));
  CHECK_EQ(host.built, 2u);
  CHECK_EQ(host.geometries[0], 0u);
  CHECK_EQ(host.geometries[1], 1u);
  CHECK_EQ(host.first_primitives[1], 37u); }

TEST(generated_empty_builds, an_empty_indirect_build_is_decoded)
{ MockTransport transport;
  vkproto::HandleIdentity handles;
  const VkAccelerationStructureBuildGeometryInfoKHR info = bottom_level(0x77u, 0u, nullptr);
  const VkDeviceAddress address = 0x30000u;
  const uint32_t        stride = 16u;
  const uint32_t       *maxima[1] = {nullptr};
  vkproto::av_vkCmdBuildAccelerationStructuresIndirectKHR(transport, handles,
                                                          reinterpret_cast<VkCommandBuffer>(0x1234u), 1u, &info,
                                                          &address, &stride, maxima);
  CapturingHost host;
  CHECK(replay(transport, vkproto::kCmd_vkCmdBuildAccelerationStructuresIndirectKHR, host));
  CHECK_EQ(host.indirect_builds, 1u);
  CHECK_EQ(host.built, 1u);
  CHECK_EQ(host.geometries[0], 0u);
  CHECK_EQ(host.indirect_address, static_cast<VkDeviceAddress>(0x30000u));
  CHECK_EQ(host.indirect_stride, 16u); }

TEST(generated_empty_builds, an_empty_host_build_is_decoded)
{ MockTransport transport;
  vkproto::HandleIdentity handles;
  const VkAccelerationStructureBuildGeometryInfoKHR info = bottom_level(0x77u, 0u, nullptr);
  const VkAccelerationStructureBuildRangeInfoKHR   *ranges[1] = {nullptr};
  static_cast<void>(vkproto::av_vkBuildAccelerationStructuresKHR(transport, handles,
                                                                 reinterpret_cast<VkDevice>(0x1234u), VK_NULL_HANDLE,
                                                                 1u, &info, ranges));
  CHECK_EQ(transport.last_command(), static_cast<uint32_t>(vkproto::kCmd_vkBuildAccelerationStructuresKHR));
  CapturingHost host;
  CHECK(replay(transport, vkproto::kCmd_vkBuildAccelerationStructuresKHR, host));
  CHECK_EQ(host.host_builds, 1u);
  CHECK_EQ(host.built, 1u);
  CHECK_EQ(host.geometries[0], 0u); }
