#include "executor/host_lifecycle_gate.hpp"
#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/generous_budget.hpp"
#include "harness/executor/vulkan_backend_probe.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

namespace {

struct Structures {
    std::uint32_t made = 0u;
    std::uint32_t destroyed = 0u;
    bool          its_device_ended_first = false;
};

Structures structures;

VKAPI_ATTR VkResult VKAPI_CALL fake_create_structure(VkDevice, const VkAccelerationStructureCreateInfoKHR *,
                                                     const VkAllocationCallbacks *, VkAccelerationStructureKHR *made)
{
    av::fake_device_call();
    structures.made++;
    *made = reinterpret_cast<VkAccelerationStructureKHR>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL fake_destroy_structure(VkDevice device, VkAccelerationStructureKHR,
                                                  const VkAllocationCallbacks *)
{
    av::fake_device_call();
    structures.destroyed++;
    structures.its_device_ended_first = av::fake_device_destroyed(device);
}

constexpr std::uint32_t device_slots = 3u;
constexpr std::uint64_t second_device = 0x1310u;

// An instance with two devices it never destroyed: the rig's, with a submit the GPU has not finished and an
// acceleration structure the guest destroyed while that submit ran, and a second one beside it; each holds host
// device slots.
struct Rig : av::VulkanWireRig {
    Rig()
    {
        av::fake_vulkan = av::FakeVulkanDriver{};
        av::fake_vulkan.families = 1u;
        av::fake_vulkan.family_flags[0] = VK_QUEUE_GRAPHICS_BIT;
        av::fake_vulkan.fence_status = VK_NOT_READY;
        structures = Structures{};
        gate.driven_by(VK_DRIVER_ID_NVIDIA_PROPRIETARY);
        backend().gate_lifecycle(&gate);
        known(physical, av::vkproto::HandleKind::device, second_device);
        av::VulkanBackendProbe probe(backend());
        served = gate.devices().take(2u * device_slots) && serve_device(device_slots) &&
                 probe.serve_device(second_device, device_slots) == av::Status::ok;
        recorder = command_buffer(pool(0u));
    }

    bool start_work() { return submit(queue, recorder, fence()); }

    bool destroy_structure_while_working()
    {
        VkAccelerationStructureCreateInfoKHR create = {};
        create.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        create.buffer = reinterpret_cast<VkBuffer>(buffer());
        create.size = 256u;
        create.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        VkAccelerationStructureKHR made = VK_NULL_HANDLE;
        const VkDevice             on = reinterpret_cast<VkDevice>(device);
        if (backend().on_vkCreateAccelerationStructureKHR(on, &create, nullptr, &made) != VK_SUCCESS) return false;
        known(device, av::vkproto::HandleKind::acceleration_structure_khr, reinterpret_cast<std::uint64_t>(made));
        backend().on_vkDestroyAccelerationStructureKHR(on, made, nullptr);
        backend().ended(reinterpret_cast<std::uint64_t>(made));
        return structures.made == 1u && structures.destroyed == 0u;
    }

    bool holds(std::uint64_t handle) { return av::VulkanBackendProbe(backend()).handles().holds(handle); }

    av::HostLifecycleGate gate;
    bool                  served = false;
    std::uint64_t         recorder = 0u;
};

}

extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{
    if (std::strcmp(name, "vkCreateAccelerationStructureKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(fake_create_structure);
    if (std::strcmp(name, "vkDestroyAccelerationStructureKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(fake_destroy_structure);
    return nullptr;
}

TEST(vulkan_instance_destroy, every_device_an_instance_still_has_ends_in_the_driver_before_the_instance_does)
{ Rig rig;
  CHECK(rig.served);
  CHECK(rig.start_work());
  CHECK(rig.destroy_structure_while_working());
  CHECK(rig.destroy_instance());
  CHECK_EQ(av::fake_vulkan.instance_destroys, 1u);
  CHECK_EQ(av::fake_vulkan.device_destroys, 2u);
  CHECK_EQ(av::fake_vulkan.devices_destroyed_before_instance, 2u);
  CHECK_EQ(av::fake_vulkan.calls_after_instance, 0u); }

TEST(vulkan_instance_destroy, a_destroy_the_gpu_still_owed_its_device_runs_through_that_device_before_it_ends)
{ Rig rig;
  CHECK(rig.served);
  CHECK(rig.start_work());
  CHECK(rig.destroy_structure_while_working());
  CHECK(rig.destroy_instance());
  CHECK_EQ(structures.destroyed, 1u);
  CHECK(!structures.its_device_ended_first);
  // The rig names its submit's fence without the driver making it, and the device ends it with every other object
  // the guest left alive: one destroy more than the driver made fences.
  CHECK_EQ(av::fake_vulkan.fences_destroyed, av::fake_vulkan.fences_made + 1u); }

TEST(vulkan_instance_destroy, an_ended_instance_leaves_no_device_state_slot_or_handle_behind)
{ Rig rig;
  CHECK(rig.served);
  CHECK(rig.start_work());
  CHECK(rig.destroy_structure_while_working());
  CHECK_EQ(rig.gate.devices().held(), 2u * device_slots);
  CHECK(rig.destroy_instance());
  av::VulkanBackendProbe probe(rig.backend());
  CHECK_EQ(rig.gate.devices().held(), 0u);
  CHECK_EQ(probe.devices_served(), 0u);
  CHECK_EQ(probe.guard().devices(), 0u);
  CHECK(!rig.holds(rig.device));
  CHECK(!rig.holds(second_device));
  CHECK(!rig.holds(rig.instance));
  CHECK(probe.handles().invariants_hold()); }

TEST(vulkan_instance_destroy, nothing_calls_into_an_ended_instance_s_devices_afterwards)
{ Rig rig;
  CHECK(rig.served);
  CHECK(rig.start_work());
  CHECK(rig.destroy_structure_while_working());
  CHECK(rig.destroy_instance());
  av::fake_vulkan.fence_status = VK_SUCCESS;
  av::GenerousBudget budget;
  CHECK(rig.backend().drain(budget.budget()));
  CHECK(!rig.backend().lost());
  rig.backend().shut_down();
  CHECK_EQ(av::fake_vulkan.calls_after_instance, 0u);
  CHECK_EQ(av::fake_vulkan.device_destroys, 2u);
  CHECK_EQ(av::fake_vulkan.instance_destroys, 1u); }

TEST(vulkan_instance_destroy, an_instance_whose_device_could_only_be_leaked_is_leaked_with_it)
{ Rig rig;
  CHECK(rig.served);
  CHECK(rig.start_work());
  CHECK(rig.destroy_structure_while_working());
  av::fake_vulkan.wait_result = VK_TIMEOUT;
  CHECK(rig.destroy_instance());
  CHECK_EQ(av::fake_vulkan.instance_destroys, 0u);
  CHECK_EQ(av::fake_vulkan.device_destroys, 1u);
  CHECK_EQ(structures.destroyed, 0u);
  CHECK_EQ(rig.gate.devices().held(), device_slots);
  CHECK_EQ(av::VulkanBackendProbe(rig.backend()).devices_served(), 0u);
  CHECK(!rig.holds(rig.instance)); }

TEST(vulkan_instance_destroy, a_session_ending_with_its_devices_alive_ends_them_the_same_way)
{ Rig rig;
  CHECK(rig.served);
  CHECK(rig.start_work());
  CHECK(rig.destroy_structure_while_working());
  rig.backend().shut_down();
  CHECK_EQ(av::fake_vulkan.devices_destroyed_before_instance, 2u);
  CHECK_EQ(structures.destroyed, 1u);
  CHECK(!structures.its_device_ended_first);
  CHECK_EQ(rig.gate.devices().held(), 0u);
  CHECK_EQ(av::VulkanBackendProbe(rig.backend()).devices_served(), 0u); }

// The session ends every object a guest left alive; this driver made none of them real.
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice, VkBuffer, const VkAllocationCallbacks *) {}
