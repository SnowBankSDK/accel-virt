#include "harness/framework/test_registry.hpp"
#include "icd/vulkan/handle_bits.hpp"
#include "icd/vulkan/unwrapped_command_buffers.hpp"

#include <cstdint>

using av::icd::HandleBits;
using av::icd::UnwrappedCommandBuffers;
using av::vkproto::HandleKind;

namespace {

class Inner final : public av::vkproto::HandleTranslation {
public:
    std::uint64_t wire_for(HandleKind, std::uint64_t handle) override { return handle + 0x1000u; }
    bool handle_for(HandleKind, std::uint64_t wire, std::uint64_t &handle) const override
    {
        handle = wire - 1u;
        return wire != 0u;
    }
    std::uint64_t template_bytes(VkDescriptorUpdateTemplate made) const override
    {
        return made != VK_NULL_HANDLE ? 48u : 0u;
    }
};

constexpr std::uint64_t hosts[3] = {0x7700u, 0x0000'7F00'0000'7701ull, 0x7702u};

}

TEST(unwrapped_command_buffers, each_name_crosses_as_the_host_handle_at_its_place)
{ Inner inner;
  UnwrappedCommandBuffers unwrapped(inner, hosts, 3u);
  for (std::uint32_t index = 0u; index < 3u; index++) {
      const VkCommandBuffer named = unwrapped.name(index);
      CHECK(named != VK_NULL_HANDLE);
      CHECK_EQ(unwrapped.wire_for(HandleKind::command_buffer, HandleBits(named).value()), hosts[index]);
  }
  CHECK(unwrapped.name(0u) != unwrapped.name(1u)); }

TEST(unwrapped_command_buffers, a_name_outside_the_list_crosses_as_no_handle)
{ Inner inner;
  UnwrappedCommandBuffers unwrapped(inner, hosts, 2u);
  CHECK_EQ(unwrapped.wire_for(HandleKind::command_buffer, 0u), 0u);
  CHECK_EQ(unwrapped.wire_for(HandleKind::command_buffer, 3u), 0u);
  CHECK_EQ(unwrapped.wire_for(HandleKind::command_buffer, 2u), hosts[1]); }

TEST(unwrapped_command_buffers, every_other_handle_is_translated_as_the_driver_does)
{ Inner inner;
  UnwrappedCommandBuffers unwrapped(inner, hosts, 3u);
  CHECK_EQ(unwrapped.wire_for(HandleKind::device, 1u), 0x1001u);
  std::uint64_t handle = 0u;
  CHECK(unwrapped.handle_for(HandleKind::device, 5u, handle));
  CHECK_EQ(handle, 4u);
  CHECK(!unwrapped.handle_for(HandleKind::device, 0u, handle));
  CHECK_EQ(unwrapped.template_bytes(reinterpret_cast<VkDescriptorUpdateTemplate>(std::uintptr_t{8})), 48u);
  CHECK_EQ(unwrapped.template_bytes(VK_NULL_HANDLE), 0u); }
