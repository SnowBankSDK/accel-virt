#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_backend_probe.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

namespace {

constexpr std::uint64_t second_device = 0x1310u;
constexpr std::uint32_t sides = 3u;

// What each device's vkCmdSetLogicOpEXT saw: how often it ran, and the owner the backend carried while it ran.
struct Side {
    std::uint32_t    calls = 0u;
    std::uint64_t    carried_handle = 0u;
    av::GuestDevice *carried_device = nullptr;
};

Side                side[sides];
av::VulkanBackend  *observed = nullptr;
bool                successor_answers = false;

void record(std::uint32_t at)
{ side[at].calls++;
  av::VulkanBackendProbe probe(*observed);
  side[at].carried_handle = probe.carried_handle();
  side[at].carried_device = probe.carried_device(); }

VKAPI_ATTR void VKAPI_CALL first_logic_op(VkCommandBuffer, VkLogicOp) { record(0u); }
VKAPI_ATTR void VKAPI_CALL second_logic_op(VkCommandBuffer, VkLogicOp) { record(1u); }
VKAPI_ATTR void VKAPI_CALL successor_logic_op(VkCommandBuffer, VkLogicOp) { record(2u); }

// The rig's device and a second one on the same physical device, both served and with every extension enabled.
struct Rig : av::VulkanWireRig {
    Rig()
    { av::fake_vulkan = av::FakeVulkanDriver{};
      for (Side &each : side) each = Side{};
      observed = &backend();
      successor_answers = false;
      ready = serve_device() && add_second() && second_recorder != 0u;
      av::VulkanBackendProbe(backend()).extend(device);
      first_recorder = command_buffer(pool(0u));
      ready = ready && first_recorder != 0u; }

    bool add_second()
    { known(physical, av::vkproto::HandleKind::device, second_device);
      av::VulkanBackendProbe probe(backend());
      if (probe.open_device(physical, second_device, &every_kind, 1u) != av::Status::ok ||
          probe.serve_device(second_device) != av::Status::ok)
          return false;
      probe.extend(second_device);
      second_recorder = command_buffer(pool(0u, second_device));
      return second_recorder != 0u; }

    bool logic_op(std::uint64_t recorder)
    { av::WireWriter writer = frame();
      writer.write_pod(recorder);
      writer.write_pod<std::uint32_t>(VK_LOGIC_OP_COPY);
      return send(av::vkproto::kCmd_vkCmdSetLogicOpEXT, writer); }

    bool destroy_second()
    { av::WireWriter writer = frame();
      writer.write_pod(second_device);
      return send(av::vkproto::kCmd_vkDestroyDevice, writer); }

    av::GuestDevice *served(std::uint64_t made) { return av::VulkanBackendProbe(backend()).served(made); }

    bool          ready = false;
    std::uint64_t first_recorder = 0u;
    std::uint64_t second_recorder = 0u;
};

}

extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *name)
{
    if (std::strcmp(name, "vkCmdSetLogicOpEXT") != 0) return nullptr;
    if (reinterpret_cast<std::uint64_t>(device) == av::VulkanWireRig::device)
        return reinterpret_cast<PFN_vkVoidFunction>(&first_logic_op);
    return successor_answers ? reinterpret_cast<PFN_vkVoidFunction>(&successor_logic_op)
                             : reinterpret_cast<PFN_vkVoidFunction>(&second_logic_op);
}

TEST(vulkan_extension_owner, an_extension_command_runs_through_the_owner_found_as_it_was_admitted)
{ Rig rig;
  CHECK(rig.ready);
  CHECK(rig.logic_op(rig.second_recorder));
  CHECK_EQ(side[1].calls, 1u);
  CHECK_EQ(side[0].calls, 0u);
  CHECK_EQ(side[1].carried_handle, rig.second_recorder);
  CHECK(side[1].carried_device != nullptr);
  CHECK(side[1].carried_device == rig.served(second_device));
  CHECK(!rig.backend().lost()); }

TEST(vulkan_extension_owner, no_owner_outlives_the_command_that_found_it)
{ Rig rig;
  CHECK(rig.ready);
  CHECK(rig.logic_op(rig.first_recorder));
  av::VulkanBackendProbe probe(rig.backend());
  CHECK_EQ(probe.carried_handle(), 0u);
  CHECK(probe.carried_device() == nullptr);
  CHECK(rig.logic_op(rig.second_recorder));
  CHECK(rig.logic_op(rig.first_recorder));
  CHECK_EQ(side[0].calls, 2u);
  CHECK_EQ(side[1].calls, 1u);
  CHECK(side[0].carried_device == rig.served(av::VulkanWireRig::device));
  CHECK_EQ(probe.carried_handle(), 0u); }

TEST(vulkan_extension_owner, a_call_made_outside_a_command_finds_its_owner_itself)
{ Rig rig;
  CHECK(rig.ready);
  CHECK(rig.logic_op(rig.first_recorder));
  rig.backend().on_vkCmdSetLogicOpEXT(reinterpret_cast<VkCommandBuffer>(rig.second_recorder), VK_LOGIC_OP_COPY);
  CHECK_EQ(side[1].calls, 1u);
  CHECK_EQ(side[1].carried_handle, 0u);
  CHECK_EQ(side[0].calls, 1u); }

TEST(vulkan_extension_owner, a_device_made_again_under_an_ended_device_s_handle_answers_for_itself)
{ Rig rig;
  CHECK(rig.ready);
  CHECK(rig.logic_op(rig.second_recorder));
  CHECK(rig.destroy_second());
  CHECK(rig.served(second_device) == nullptr);
  successor_answers = true;
  CHECK(rig.add_second());
  CHECK(rig.logic_op(rig.second_recorder));
  CHECK_EQ(side[1].calls, 1u);
  CHECK_EQ(side[2].calls, 1u);
  CHECK(side[2].carried_device == rig.served(second_device));
  CHECK(!rig.backend().lost()); }
