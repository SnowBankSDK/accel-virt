#include "harness/framework/test_registry.hpp"
#include "harness/guest/mock_kmt.hpp"
#include "harness/guest/scripted_host.hpp"
#include "harness/icd/icd_rig.hpp"
#include "icd/vulkan/icd_root.hpp"
#include "proto/generated/vulkan/vk_protocol_ids.h"
#include "proto/submission/command_header.hpp"
#include "proto/wire/wire_writer.hpp"

#include <cstdint>

using av::CommandHeader;
using av::IcdRig;
using av::MockKmt;
using av::ScriptedHost;
using av::WireWriter;
using namespace av::vkproto;

namespace av::icd {

struct IcdRootProbe {
    static std::uint32_t private_values(IcdRoot &root) { return root.private_data_.live(); }
};

}

using av::icd::IcdRootProbe;

namespace {

using CreateDevice = VkResult (*)(VkPhysicalDevice, const VkDeviceCreateInfo *, const VkAllocationCallbacks *,
                                  VkDevice *);
using DestroyDevice = void (*)(VkDevice, const VkAllocationCallbacks *);
using SetPrivateData = VkResult (*)(VkDevice, VkObjectType, std::uint64_t, VkPrivateDataSlot, std::uint64_t);
using GetPrivateData = void (*)(VkDevice, VkObjectType, std::uint64_t, VkPrivateDataSlot, std::uint64_t *);
using DestroySlot = void (*)(VkDevice, VkPrivateDataSlot, const VkAllocationCallbacks *);
using DestroySwapchain = void (*)(VkDevice, VkSwapchainKHR, const VkAllocationCallbacks *);

constexpr std::uint64_t slot_host = 0x9100u;
constexpr std::uint64_t swapchain_handle = 0x9200u;
constexpr std::uint64_t buffer_host = 0x9300u;

class PrivateRig {
public:
    PrivateRig()
    {
        instance_ = rig_.create_instance();
        const VkPhysicalDevice physical_device = rig_.physical_device(instance_);
        VkDeviceCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        rig_.host().vk_handle(0, ScriptedHost::vk_device);
        CHECK_EQ(entry<CreateDevice>("vkCreateDevice")(physical_device, &info, nullptr, &device_), VK_SUCCESS);
    }
    ~PrivateRig() { rig_.destroy_instance(instance_); }

    IcdRig  &rig() { return rig_; }
    VkDevice device() const { return device_; }

    template <typename Function>
    Function entry(const char *name) { return rig_.entry<Function>(instance_, name); }

    VkResult set(VkObjectType type, std::uint64_t object, std::uint64_t slot, std::uint64_t value)
    {
        return entry<SetPrivateData>("vkSetPrivateData")(device_, type, object,
                                                         reinterpret_cast<VkPrivateDataSlot>(slot), value);
    }

    std::uint64_t get(VkObjectType type, std::uint64_t object, std::uint64_t slot)
    {
        std::uint64_t value = 0xDEADu;
        entry<GetPrivateData>("vkGetPrivateData")(device_, type, object, reinterpret_cast<VkPrivateDataSlot>(slot),
                                                  &value);
        return value;
    }

    std::uint32_t last_command() { return rig_.kmt().command_id(rig_.kmt().commands() - 1u); }

private:
    IcdRig     rig_;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDevice   device_ = VK_NULL_HANDLE;
};

}

TEST(icd_private_data, a_swapchain_s_private_data_stays_in_the_guest_and_reads_back)
{ PrivateRig          rig;
  const std::uint32_t commands = rig.rig().kmt().commands();
  CHECK_EQ(rig.set(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot_host, 77u), VK_SUCCESS);
  CHECK_EQ(rig.get(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot_host), 77u);
  CHECK_EQ(rig.get(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot_host + 1u), 0u);
  CHECK_EQ(rig.get(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle + 1u, slot_host), 0u);
  CHECK_EQ(rig.set(VK_OBJECT_TYPE_SURFACE_KHR, 0x9400u, slot_host, 5u), VK_SUCCESS);
  CHECK_EQ(rig.get(VK_OBJECT_TYPE_SURFACE_KHR, 0x9400u, slot_host), 5u);
  int stack = 0;
  const std::uint64_t stranger = reinterpret_cast<std::uintptr_t>(&stack);
  CHECK_EQ(rig.set(VK_OBJECT_TYPE_QUEUE, stranger, slot_host, 6u), VK_SUCCESS);
  CHECK_EQ(rig.get(VK_OBJECT_TYPE_QUEUE, stranger, slot_host), 6u);
  CHECK_EQ(rig.rig().kmt().commands(), commands);
  CHECK_EQ(IcdRootProbe::private_values(rig.rig().root()), 3u);
  CHECK(rig.rig().root().invariants_hold()); }

TEST(icd_private_data, an_object_the_host_made_has_its_private_data_kept_by_the_host)
{ PrivateRig rig;
  rig.rig().host().vk_result(VK_SUCCESS);
  CHECK_EQ(rig.set(VK_OBJECT_TYPE_BUFFER, buffer_host, slot_host, 9u), VK_SUCCESS);
  CHECK_EQ(rig.last_command(), static_cast<std::uint32_t>(kCmd_vkSetPrivateData));
  std::uint8_t answer[MockKmt::max_answer] = {};
  WireWriter   writer(answer, sizeof answer);
  writer.write_pod<std::int32_t>(VK_SUCCESS);
  writer.write_pod<std::uint64_t>(1234u);
  rig.rig().kmt().queue_answer(answer, static_cast<std::uint32_t>(writer.offset()));
  CHECK_EQ(rig.get(VK_OBJECT_TYPE_BUFFER, buffer_host, slot_host), 1234u);
  CHECK_EQ(rig.last_command(), static_cast<std::uint32_t>(kCmd_vkGetPrivateData));
  const std::uint64_t device = reinterpret_cast<std::uintptr_t>(rig.device());
  rig.rig().host().vk_result(VK_SUCCESS);
  CHECK_EQ(rig.set(VK_OBJECT_TYPE_DEVICE, device, slot_host, 3u), VK_SUCCESS);
  CHECK_EQ(rig.last_command(), static_cast<std::uint32_t>(kCmd_vkSetPrivateData));
  CHECK_EQ(IcdRootProbe::private_values(rig.rig().root()), 0u); }

TEST(icd_private_data, a_slot_a_swapchain_or_a_device_destroyed_takes_its_guest_values_with_it)
{ PrivateRig rig;
  CHECK_EQ(rig.set(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot_host, 1u), VK_SUCCESS);
  CHECK_EQ(rig.set(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot_host + 1u, 2u), VK_SUCCESS);
  CHECK_EQ(rig.set(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle + 1u, slot_host + 1u, 3u), VK_SUCCESS);
  rig.entry<DestroySlot>("vkDestroyPrivateDataSlot")(rig.device(), reinterpret_cast<VkPrivateDataSlot>(slot_host),
                                                     nullptr);
  CHECK_EQ(rig.last_command(), static_cast<std::uint32_t>(kCmd_vkDestroyPrivateDataSlot));
  CHECK_EQ(rig.get(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot_host), 0u);
  CHECK_EQ(rig.get(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot_host + 1u), 2u);
  rig.entry<DestroySwapchain>("vkDestroySwapchainKHR")(rig.device(),
                                                       reinterpret_cast<VkSwapchainKHR>(swapchain_handle), nullptr);
  CHECK_EQ(rig.get(VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot_host + 1u), 0u);
  CHECK_EQ(IcdRootProbe::private_values(rig.rig().root()), 1u);
  rig.entry<DestroyDevice>("vkDestroyDevice")(rig.device(), nullptr);
  CHECK_EQ(IcdRootProbe::private_values(rig.rig().root()), 0u);
  CHECK(rig.rig().root().invariants_hold()); }

TEST(icd_private_data, a_foreign_device_keeps_nothing_and_sends_nothing)
{ PrivateRig          rig;
  int                 stack = 0;
  const VkDevice      foreign = reinterpret_cast<VkDevice>(&stack);
  const std::uint32_t commands = rig.rig().kmt().commands();
  CHECK_EQ(rig.entry<SetPrivateData>("vkSetPrivateData")(foreign, VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle,
                                                         reinterpret_cast<VkPrivateDataSlot>(slot_host), 1u),
           VK_ERROR_OUT_OF_HOST_MEMORY);
  std::uint64_t value = 9u;
  rig.entry<GetPrivateData>("vkGetPrivateData")(foreign, VK_OBJECT_TYPE_BUFFER, buffer_host,
                                                reinterpret_cast<VkPrivateDataSlot>(slot_host), &value);
  CHECK_EQ(value, 0u);
  rig.entry<DestroySlot>("vkDestroyPrivateDataSlot")(foreign, reinterpret_cast<VkPrivateDataSlot>(slot_host),
                                                     nullptr);
  CHECK_EQ(rig.rig().kmt().commands(), commands);
  CHECK_EQ(rig.rig().log().holding("on a device this driver did not make"), 3u);
  CHECK_EQ(IcdRootProbe::private_values(rig.rig().root()), 0u); }

TEST(icd_private_data, the_roots_methods_answer_as_its_entry_points_do)
{ PrivateRig rig;
  av::icd::IcdRoot &root = rig.rig().root();
  const VkPrivateDataSlot slot = reinterpret_cast<VkPrivateDataSlot>(slot_host);
  CHECK_EQ(root.set_private_data(rig.device(), VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot, 8u), VK_SUCCESS);
  std::uint64_t value = 0u;
  root.get_private_data(rig.device(), VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot, &value);
  CHECK_EQ(value, 8u);
  root.destroy_swapchain(rig.device(), reinterpret_cast<VkSwapchainKHR>(swapchain_handle));
  root.get_private_data(rig.device(), VK_OBJECT_TYPE_SWAPCHAIN_KHR, swapchain_handle, slot, &value);
  CHECK_EQ(value, 0u);
  root.destroy_private_data_slot(rig.device(), slot, nullptr);
  CHECK_EQ(rig.last_command(), static_cast<std::uint32_t>(kCmd_vkDestroyPrivateDataSlot)); }
