/* Every handle a Vulkan call carries crosses as the 64-bit number the host
 * knows it by, translated on each side (feature 042): the handles a
 * structure holds in a fixed array - a device group's physical devices - as
 * much as any other, whatever the width of the guest's pointers, and the
 * handle private data names beside its VkObjectType. A number the host made
 * no such object for is refused before the driver sees it. */
#include "harness/framework/test_registry.hpp"
#include "harness/transport/mock_transport.hpp"
#include "proto/generated/vulkan/vk_default_dispatch.h"
#include "proto/generated/vulkan/vk_dispatch_client.h"
#include "proto/generated/vulkan/vk_dispatch_server.h"
#include "proto/generated/vulkan/vk_protocol_ids.h"
#include "proto/generated/vulkan/vk_serialize.h"
#include "proto/wire/wire_arena.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

using av::MockTransport;
using av::WireArena;
using av::WireReader;
using av::WireWriter;

namespace {

constexpr std::size_t   frame_bytes = 1024u;
constexpr std::size_t   arena_bytes = 4096u;
constexpr std::uint64_t first_device = 0x1111222233334444u;
constexpr std::uint64_t second_device = 0x5555666677778888u;
constexpr std::uint64_t made_device = 0xD000u;
constexpr std::uint64_t made_buffer = 0xB000u;
constexpr std::uint64_t made_slot = 0x5100u;
constexpr std::uint64_t guest_pointer = 0x00007FF612340000u;

/* The host's side: the handles it made are the only numbers it names. */
class KnownHandles final : public av::vkproto::HandleTranslation {
public:
    std::uint64_t wire_for(av::vkproto::HandleKind, std::uint64_t handle) override { return handle; }
    bool handle_for(av::vkproto::HandleKind kind, std::uint64_t wire, std::uint64_t &handle) const override
    { asked_ = kind;
      if (wire != first_device && wire != second_device && wire != made_device) return false;
      handle = wire;
      return true; }
    std::uint64_t template_bytes(VkDescriptorUpdateTemplate) const override { return 0u; }

    av::vkproto::HandleKind asked() const { return asked_; }

private:
    mutable av::vkproto::HandleKind asked_ = av::vkproto::HandleKind::instance;
};

/* The guest's side: a dispatchable handle is the loader's object, and the
 * number the host knows it by is another. */
class LoaderHandles final : public av::vkproto::HandleTranslation {
public:
    std::uint64_t wire_for(av::vkproto::HandleKind kind, std::uint64_t handle) override
    { if (kind == av::vkproto::HandleKind::device && handle == guest_pointer) return made_device;
      if (kind == av::vkproto::HandleKind::device) return 0u;
      return handle; }
    bool handle_for(av::vkproto::HandleKind, std::uint64_t wire, std::uint64_t &handle) const override
    { handle = wire;
      return true; }
    std::uint64_t template_bytes(VkDescriptorUpdateTemplate) const override { return 0u; }
};

VkPhysicalDeviceGroupProperties two_devices()
{ VkPhysicalDeviceGroupProperties group = {};
  group.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GROUP_PROPERTIES;
  group.physicalDeviceCount = 2u;
  std::memcpy(&group.physicalDevices[0], &first_device, sizeof first_device);
  std::memcpy(&group.physicalDevices[1], &second_device, sizeof second_device);
  group.subsetAllocation = VK_TRUE;
  return group; }

std::size_t group_frame(std::uint8_t (&frame)[frame_bytes], const VkPhysicalDeviceGroupProperties &group)
{ av::vkproto::HandleIdentity handles;
  WireWriter                  writer(frame, sizeof frame);
  av::vkproto::serialize_VkPhysicalDeviceGroupProperties(writer, handles, group);
  CHECK_STATUS(writer.status(), av::Status::ok);
  return writer.offset(); }

std::uint64_t number_of(VkPhysicalDevice device)
{ std::uint64_t number = 0u;
  std::memcpy(&number, &device, sizeof device);
  return number; }

}  // namespace

/* A group's physical devices cross as the handles they are, 8 bytes each and
 * only as many as it counts - never the array's bytes, which are 4 a slot on
 * a 32-bit guest and 8 on the host - so the fields after them stay where
 * both sides read them. */
TEST(generated_vulkan_handles, a_groups_physical_devices_cross_one_by_one_at_the_wires_width)
{ std::uint8_t frame[frame_bytes] = {};
  const std::size_t length = group_frame(frame, two_devices());
  constexpr std::size_t head = sizeof(std::uint32_t) + 1u + sizeof(std::uint32_t);
  CHECK_EQ(length, head + 2u * sizeof(std::uint64_t) + sizeof(VkBool32));
  std::uint64_t on_wire[2] = {};
  std::memcpy(on_wire, frame + head, sizeof on_wire);
  CHECK(on_wire[0] == first_device);
  CHECK(on_wire[1] == second_device);

  std::uint8_t                    block[arena_bytes];
  WireArena                       arena(block, sizeof block);
  WireReader                      reader(frame, length);
  KnownHandles                    handles;
  VkPhysicalDeviceGroupProperties received = {};
  std::memset(&received.physicalDevices, 0xA5, sizeof received.physicalDevices);
  CHECK(av::vkproto::deserialize_VkPhysicalDeviceGroupProperties(reader, handles, &received, arena));
  CHECK_EQ(reader.remaining(), 0u);
  CHECK_EQ(received.physicalDeviceCount, 2u);
  CHECK(number_of(received.physicalDevices[0]) == first_device);
  CHECK(number_of(received.physicalDevices[1]) == second_device);
  for (std::uint32_t slot = 2u; slot < VK_MAX_DEVICE_GROUP_SIZE; slot++)
      CHECK(received.physicalDevices[slot] == VK_NULL_HANDLE);
  CHECK_EQ(received.subsetAllocation, VK_TRUE);
  CHECK(handles.asked() == av::vkproto::HandleKind::physical_device); }

/* Each number a group names is a physical device the decoding side knows,
 * or the group is refused; one counting more devices than a group holds is
 * refused before any is read. */
TEST(generated_vulkan_handles, a_group_naming_an_unknown_device_or_too_many_is_refused)
{ VkPhysicalDeviceGroupProperties group = two_devices();
  const std::uint64_t stranger = 0x9999u;
  std::memcpy(&group.physicalDevices[1], &stranger, sizeof stranger);
  std::uint8_t frame[frame_bytes] = {};
  std::size_t  length = group_frame(frame, group);
  std::uint8_t block[arena_bytes];
  { WireArena                       arena(block, sizeof block);
    WireReader                      reader(frame, length);
    KnownHandles                    handles;
    VkPhysicalDeviceGroupProperties received = {};
    CHECK(!av::vkproto::deserialize_VkPhysicalDeviceGroupProperties(reader, handles, &received, arena)); }
  group = two_devices();
  length = group_frame(frame, group);
  const std::uint32_t too_many = VK_MAX_DEVICE_GROUP_SIZE + 1u;
  std::memcpy(frame + sizeof(std::uint32_t) + 1u, &too_many, sizeof too_many);
  WireArena                       arena(block, sizeof block);
  WireReader                      reader(frame, length);
  KnownHandles                    handles;
  VkPhysicalDeviceGroupProperties received = {};
  CHECK(!av::vkproto::deserialize_VkPhysicalDeviceGroupProperties(reader, handles, &received, arena)); }

/* The guest's ICD is handed each device's full 64-bit number beside the
 * group: on a 32-bit guest the group's own slot is a 4-byte pointer, and the
 * number it wraps into the loader's object would be cut in half there. */
TEST(generated_vulkan_handles, the_icd_is_handed_every_device_of_every_group_at_full_width)
{ std::uint8_t reply[frame_bytes] = {};
  WireWriter   writer(reply, sizeof reply);
  writer.write_pod<std::int32_t>(VK_SUCCESS);
  writer.write_pod<std::uint32_t>(2u);
  av::vkproto::HandleIdentity identity;
  VkPhysicalDeviceGroupProperties second = two_devices();
  second.physicalDeviceCount = 1u;
  std::memcpy(&second.physicalDevices[0], &second_device, sizeof second_device);
  av::vkproto::serialize_VkPhysicalDeviceGroupProperties(writer, identity, two_devices());
  av::vkproto::serialize_VkPhysicalDeviceGroupProperties(writer, identity, second);
  CHECK_STATUS(writer.status(), av::Status::ok);
  MockTransport transport;
  transport.set_reply(reply, writer.offset());

  VkPhysicalDeviceGroupProperties groups[2] = {};
  for (VkPhysicalDeviceGroupProperties &group : groups) group.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GROUP_PROPERTIES;
  std::uint64_t staged[2u * VK_MAX_DEVICE_GROUP_SIZE] = {};
  std::uint32_t count = 2u;
  const VkInstance instance = reinterpret_cast<VkInstance>(std::uintptr_t{0x1000u});
  CHECK(av::vkproto::av_vkEnumeratePhysicalDeviceGroups(transport, identity, instance, &count, groups, staged) ==
        VK_SUCCESS);
  CHECK_EQ(count, 2u);
  CHECK(staged[0] == first_device);
  CHECK(staged[1] == second_device);
  CHECK(staged[2] == 0u);
  CHECK(staged[VK_MAX_DEVICE_GROUP_SIZE] == second_device);
  CHECK(staged[VK_MAX_DEVICE_GROUP_SIZE + 1u] == 0u);
  CHECK_EQ(groups[1].physicalDeviceCount, 1u); }

namespace {

/* A driver that keeps what private data reached it. */
class PrivateData final : public av::vkproto::DefaultServerDispatch {
public:
    bool handle_for(av::vkproto::HandleKind kind, std::uint64_t wire, std::uint64_t &handle) const override
    { const bool device = kind == av::vkproto::HandleKind::device && wire == made_device;
      const bool buffer = kind == av::vkproto::HandleKind::buffer && wire == made_buffer;
      const bool slot = kind == av::vkproto::HandleKind::private_data_slot && wire == made_slot;
      if (!device && !buffer && !slot) return false;
      handle = wire;
      return true; }

    VkResult on_vkSetPrivateData(VkDevice, VkObjectType type, std::uint64_t object, VkPrivateDataSlot,
                                 std::uint64_t) override
    { calls_++;
      type_ = type;
      object_ = object;
      return VK_SUCCESS; }

    std::uint32_t calls() const { return calls_; }
    VkObjectType  type() const { return type_; }
    std::uint64_t object() const { return object_; }

private:
    std::uint32_t calls_ = 0u;
    VkObjectType  type_ = VK_OBJECT_TYPE_UNKNOWN;
    std::uint64_t object_ = 0u;
};

/* vkSetPrivateData as the guest's wire carries it, decoded by the host:
 * whether the host took it. */
bool host_sets(PrivateData &driver, std::uint32_t type, std::uint64_t object)
{ std::uint8_t request[frame_bytes] = {};
  WireWriter   writer(request, sizeof request);
  writer.write_pod(made_device);
  writer.write_pod(type);
  writer.write_pod(object);
  writer.write_pod(made_slot);
  writer.write_pod(std::uint64_t{0x77u});
  std::uint8_t answer[frame_bytes] = {};
  WireWriter   reply(answer, sizeof answer);
  std::uint8_t block[arena_bytes];
  WireArena    arena(block, sizeof block);
  WireReader   reader(request, writer.offset());
  return av::vkproto::dispatch_command(driver, av::vkproto::kCmd_vkSetPrivateData, reader, reply, arena); }

}  // namespace

/* The handle private data is set on is the one its VkObjectType names, and
 * the host takes it only as that kind of handle it made: a guest's own
 * pointer - its loader's device - or a number naming nothing is refused, as
 * is a type no handle has, and the driver never casts either to an object. */
TEST(generated_vulkan_handles, private_data_names_only_an_object_the_host_made_as_the_type_it_says)
{ PrivateData driver;
  CHECK(host_sets(driver, VK_OBJECT_TYPE_DEVICE, made_device));
  CHECK_EQ(driver.calls(), 1u);
  CHECK_EQ(driver.type(), VK_OBJECT_TYPE_DEVICE);
  CHECK(driver.object() == made_device);
  CHECK(host_sets(driver, VK_OBJECT_TYPE_BUFFER, made_buffer));
  CHECK_EQ(driver.calls(), 2u);

  CHECK(!host_sets(driver, VK_OBJECT_TYPE_DEVICE, guest_pointer));
  CHECK(!host_sets(driver, VK_OBJECT_TYPE_BUFFER, made_device));
  CHECK(!host_sets(driver, VK_OBJECT_TYPE_DEVICE, made_buffer));
  CHECK(!host_sets(driver, VK_OBJECT_TYPE_UNKNOWN, made_device));
  CHECK(!host_sets(driver, 0x7FFF0000u, made_device));
  CHECK_EQ(driver.calls(), 2u); }

/* The guest sends the handle as the host knows it: a dispatchable object is
 * the loader's, and its number on the wire is the host's, never the
 * guest's own address. */
TEST(generated_vulkan_handles, private_data_on_a_dispatchable_object_crosses_as_the_hosts_handle)
{ MockTransport transport;
  std::uint8_t  reply[sizeof(std::int32_t)] = {};
  transport.set_reply(reply, sizeof reply);
  LoaderHandles handles;
  const VkDevice device = reinterpret_cast<VkDevice>(std::uintptr_t{guest_pointer});
  const VkPrivateDataSlot slot = reinterpret_cast<VkPrivateDataSlot>(std::uintptr_t{made_slot});
  CHECK(av::vkproto::av_vkSetPrivateData(transport, handles, device, VK_OBJECT_TYPE_DEVICE, guest_pointer, slot,
                                         0x77u) == VK_SUCCESS);
  WireReader    sent(transport.last_payload(), transport.last_length());
  std::uint64_t named_device = 0u;
  std::uint32_t type = 0u;
  std::uint64_t object = 0u;
  CHECK(sent.read_pod(named_device) && sent.read_pod(type) && sent.read_pod(object));
  CHECK(named_device == made_device);
  CHECK_EQ(type, static_cast<std::uint32_t>(VK_OBJECT_TYPE_DEVICE));
  CHECK(object == made_device); }
