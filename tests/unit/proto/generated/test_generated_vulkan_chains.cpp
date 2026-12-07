/* A pNext chain off the wire is the guest's to write, and a hostile guest
 * writes what it likes (feature 042). What the host decodes from one is
 * bounded by the registry, never by the guest: the chain crosses flat, a
 * structure the root may not hold or may hold only once is refused, and a
 * structure is the type its place on the wire names, never the one written
 * into it. What the profile cannot carry - a structure holding a function
 * pointer, or one of an extension it never offers - is never sent and never
 * taken. */
#include "harness/framework/test_registry.hpp"
#include "proto/generated/vulkan/vk_serialize.h"
#include "proto/wire/wire_arena.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

using av::WireArena;
using av::WireReader;
using av::WireWriter;

namespace {

constexpr std::size_t frame_bytes = 4096u;
constexpr std::size_t arena_bytes = 8192u;
constexpr std::size_t flag_bytes = sizeof(VkBool32);
/* The features of each structure, from the first to the last, without the
 * padding after them. */
constexpr std::size_t eleven_bytes = offsetof(VkPhysicalDeviceVulkan11Features, shaderDrawParameters) + flag_bytes -
                                     offsetof(VkPhysicalDeviceVulkan11Features, storageBuffer16BitAccess);
constexpr std::size_t twelve_bytes = offsetof(VkPhysicalDeviceVulkan12Features, subgroupBroadcastDynamicId) +
                                     flag_bytes - offsetof(VkPhysicalDeviceVulkan12Features, samplerMirrorClampToEdge);

/* The fields of a structure all of whose members are VkBool32 - the
 * features - as the wire carries them, each `value`. */
void write_flags(WireWriter &writer, std::size_t bytes, VkBool32 value)
{ for (std::size_t offset = 0u; offset < bytes; offset += flag_bytes) writer.write_pod(value); }

/* One structure of a chain as the wire carries it: there is one, of `type`;
 * its fields follow. */
void write_node(WireWriter &writer, VkStructureType type)
{ writer.write_varint(1u);
  writer.write_pod(static_cast<std::uint32_t>(type)); }

void write_vulkan_11(WireWriter &writer, VkBool32 value)
{ write_node(writer, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
  write_flags(writer, eleven_bytes, value); }

void write_vulkan_12(WireWriter &writer, VkBool32 value)
{ write_node(writer, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
  write_flags(writer, twelve_bytes, value); }

/* VkPhysicalDeviceFeatures2 as a guest could send it: its type, the chain
 * `chain` writes, the end of the chain, its features. */
template <typename Chain>
std::size_t features_frame(std::uint8_t (&frame)[frame_bytes], Chain chain,
                           VkStructureType type = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                           VkBool32 features = VK_TRUE)
{ WireWriter writer(frame, sizeof frame);
  writer.write_pod(static_cast<std::uint32_t>(type));
  chain(writer);
  writer.write_varint(0u);
  write_flags(writer, sizeof(VkPhysicalDeviceFeatures), features);
  CHECK_STATUS(writer.status(), av::Status::ok);
  return writer.offset(); }

/* What the host makes of `length` bytes of `frame` as a
 * VkPhysicalDeviceFeatures2, into `out` over `block`. */
bool host_decodes(const std::uint8_t (&frame)[frame_bytes], std::size_t length, VkPhysicalDeviceFeatures2 &out,
                  std::uint8_t (&block)[arena_bytes])
{ const av::vkproto::HandleIdentity handles;
  WireArena                         arena(block, sizeof block);
  WireReader                        reader(frame, length);
  out = {};
  return av::vkproto::deserialize_VkPhysicalDeviceFeatures2(reader, handles, &out, arena) &&
         reader.remaining() == 0u; }

/* `sent` as the guest's ICD writes it, into `frame`: its length. */
template <typename T, typename Write>
std::size_t encoded(std::uint8_t (&frame)[frame_bytes], Write write, const T &sent)
{ av::vkproto::HandleIdentity handles;
  WireWriter                  writer(frame, sizeof frame);
  write(writer, handles, sent);
  CHECK_STATUS(writer.status(), av::Status::ok);
  return writer.offset(); }

bool same_frame(const std::uint8_t (&left)[frame_bytes], std::size_t left_length,
                const std::uint8_t (&right)[frame_bytes], std::size_t right_length)
{ return left_length == right_length && std::memcmp(left, right, left_length) == 0; }

const VkBaseOutStructure *next_of(const void *structure)
{ return static_cast<const VkBaseOutStructure *>(structure)->pNext; }

}  // namespace

/* Each structure crosses as its type and its fields, one after the other:
 * no structure carries the rest of the chain inside it, so decoding a chain
 * is a loop the guest cannot make recurse. */
TEST(generated_vulkan_chains, a_chain_crosses_flat_and_arrives_in_the_order_sent)
{ VkPhysicalDeviceVulkan12Features twelve = {};
  twelve.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  twelve.timelineSemaphore = VK_TRUE;
  VkPhysicalDeviceVulkan11Features eleven = {};
  eleven.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  eleven.pNext = &twelve;
  eleven.multiview = VK_TRUE;
  VkPhysicalDeviceFeatures2 sent = {};
  sent.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  sent.pNext = &eleven;
  std::uint8_t frame[frame_bytes] = {};
  const std::size_t length = encoded(frame, av::vkproto::serialize_VkPhysicalDeviceFeatures2, sent);

  std::uint8_t block[arena_bytes];
  VkPhysicalDeviceFeatures2 received = {};
  CHECK(host_decodes(frame, length, received, block));
  CHECK_EQ(received.sType, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
  const auto *first = reinterpret_cast<const VkPhysicalDeviceVulkan11Features *>(received.pNext);
  CHECK(first != nullptr && first != &eleven);
  if (first == nullptr) return;
  CHECK_EQ(first->sType, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
  CHECK_EQ(first->multiview, VK_TRUE);
  const auto *second = reinterpret_cast<const VkPhysicalDeviceVulkan12Features *>(first->pNext);
  CHECK(second != nullptr && second != &twelve);
  if (second == nullptr) return;
  CHECK_EQ(second->sType, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
  CHECK_EQ(second->timelineSemaphore, VK_TRUE);
  CHECK_EQ(second->drawIndirectCount, VK_FALSE);
  CHECK(second->pNext == nullptr);

  std::uint8_t flat[frame_bytes] = {};
  const std::size_t flat_length = features_frame(
      flat,
      [](WireWriter &writer) {
          VkPhysicalDeviceVulkan11Features fields = {};
          fields.multiview = VK_TRUE;
          write_node(writer, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
          writer.write(&fields.storageBuffer16BitAccess, eleven_bytes);
          VkPhysicalDeviceVulkan12Features more = {};
          more.timelineSemaphore = VK_TRUE;
          write_node(writer, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
          writer.write(&more.samplerMirrorClampToEdge, twelve_bytes);
      },
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, VK_FALSE);
  CHECK(same_frame(frame, length, flat, flat_length)); }

/* A structure the profile has no extension for, a structure holding a
 * function pointer - the loader's direct-driver list, a debug messenger -
 * reaches no chain the host decodes: the guest's ICD drops it, and the host
 * refuses a frame that names it. */
TEST(generated_vulkan_chains, a_structure_outside_the_profile_is_never_sent_and_refused)
{ std::uint8_t bare[frame_bytes] = {};
  VkInstanceCreateInfo sent = {};
  sent.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  const std::size_t bare_length = encoded(bare, av::vkproto::serialize_VkInstanceCreateInfo, sent);

  VkDirectDriverLoadingInfoLUNARG driver = {};
  driver.sType = VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_INFO_LUNARG;
  driver.pfnGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddrLUNARG>(std::uintptr_t{0x41414141u});
  VkDirectDriverLoadingListLUNARG drivers = {};
  drivers.sType = VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_LIST_LUNARG;
  drivers.mode = VK_DIRECT_DRIVER_LOADING_MODE_EXCLUSIVE_LUNARG;
  drivers.driverCount = 1u;
  drivers.pDrivers = &driver;
  VkDebugUtilsMessengerCreateInfoEXT messenger = {};
  messenger.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
  messenger.pNext = &drivers;
  messenger.pfnUserCallback = reinterpret_cast<PFN_vkDebugUtilsMessengerCallbackEXT>(std::uintptr_t{0x42424242u});
  sent.pNext = &messenger;
  std::uint8_t chained[frame_bytes] = {};
  const std::size_t chained_length = encoded(chained, av::vkproto::serialize_VkInstanceCreateInfo, sent);
  CHECK(same_frame(chained, chained_length, bare, bare_length));

  /* The same frame with the list named in its chain, its function pointer
   * after it as the registry lays the structure out. */
  CHECK_EQ(bare[sizeof(std::uint32_t)], 0u);
  const VkStructureType hostile[] = {VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_LIST_LUNARG,
                                     VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
                                     VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT,
                                     VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT};
  for (const VkStructureType type : hostile) {
      std::uint8_t frame[frame_bytes] = {};
      WireWriter   writer(frame, sizeof frame);
      writer.write(bare, sizeof(std::uint32_t));
      write_node(writer, type);
      writer.write_pod(std::uint64_t{0x41414141u});
      writer.write_varint(0u);
      writer.write(bare + sizeof(std::uint32_t) + 1u, bare_length - sizeof(std::uint32_t) - 1u);
      std::uint8_t                      block[arena_bytes];
      WireArena                         arena(block, sizeof block);
      WireReader                        reader(frame, writer.offset());
      const av::vkproto::HandleIdentity handles;
      VkInstanceCreateInfo              received = {};
      CHECK(!av::vkproto::deserialize_VkInstanceCreateInfo(reader, handles, &received, arena));
  } }

/* A structure Vulkan does not let extend the root - an image's format list in
 * a features query - is not sent, and refused when it arrives. */
TEST(generated_vulkan_chains, a_structure_that_does_not_extend_the_root_is_never_sent_and_refused)
{ VkFormat                 format = VK_FORMAT_R8G8B8A8_UNORM;
  VkImageFormatListCreateInfo list = {};
  list.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO;
  list.viewFormatCount = 1u;
  list.pViewFormats = &format;
  VkPhysicalDeviceFeatures2 sent = {};
  sent.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  sent.pNext = &list;
  std::uint8_t frame[frame_bytes] = {};
  const std::size_t length = encoded(frame, av::vkproto::serialize_VkPhysicalDeviceFeatures2, sent);
  std::uint8_t block[arena_bytes];
  VkPhysicalDeviceFeatures2 received = {};
  CHECK(host_decodes(frame, length, received, block));
  CHECK(received.pNext == nullptr);

  std::uint8_t hostile[frame_bytes] = {};
  const std::size_t hostile_length = features_frame(hostile, [](WireWriter &writer) {
      write_node(writer, VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO);
      writer.write_pod(std::uint32_t{1u});
      writer.write_pod(std::uint8_t{1u});
      writer.write_pod(static_cast<std::uint32_t>(VK_FORMAT_R8G8B8A8_UNORM));
  });
  CHECK(!host_decodes(hostile, hostile_length, received, block)); }

/* Vulkan lets a structure appear in a chain once unless the registry says it
 * may repeat: a second one is not sent, and refused when it arrives. One
 * that may repeat - a device's private data slots - may. */
TEST(generated_vulkan_chains, a_structure_repeated_in_a_chain_is_never_sent_and_refused)
{ VkPhysicalDeviceVulkan11Features again = {};
  again.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  again.multiview = VK_TRUE;
  VkPhysicalDeviceVulkan11Features once = {};
  once.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  once.pNext = &again;
  VkPhysicalDeviceFeatures2 sent = {};
  sent.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  sent.pNext = &once;
  std::uint8_t frame[frame_bytes] = {};
  const std::size_t length = encoded(frame, av::vkproto::serialize_VkPhysicalDeviceFeatures2, sent);
  std::uint8_t block[arena_bytes];
  VkPhysicalDeviceFeatures2 received = {};
  CHECK(host_decodes(frame, length, received, block));
  CHECK(received.pNext != nullptr);
  if (received.pNext == nullptr) return;
  CHECK(next_of(received.pNext) == nullptr);
  CHECK_EQ(reinterpret_cast<const VkPhysicalDeviceVulkan11Features *>(received.pNext)->multiview, VK_FALSE);

  std::uint8_t distinct[frame_bytes] = {};
  const std::size_t distinct_length = features_frame(distinct, [](WireWriter &writer) {
      write_vulkan_11(writer, VK_TRUE);
      write_vulkan_12(writer, VK_TRUE);
  });
  CHECK(host_decodes(distinct, distinct_length, received, block));
  std::uint8_t repeated[frame_bytes] = {};
  const std::size_t repeated_length = features_frame(repeated, [](WireWriter &writer) {
      write_vulkan_11(writer, VK_TRUE);
      write_vulkan_12(writer, VK_TRUE);
      write_vulkan_11(writer, VK_FALSE);
  });
  CHECK(!host_decodes(repeated, repeated_length, received, block)); }

namespace {

/* A VkDeviceCreateInfo with no queues, whose chain is `slots` private data
 * structures - the one structure of a device chain that may repeat. */
std::size_t device_frame(std::uint8_t *frame, std::size_t bytes, std::uint32_t slots)
{ std::uint8_t bare[frame_bytes] = {};
  VkDeviceCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  const std::size_t bare_length = encoded(bare, av::vkproto::serialize_VkDeviceCreateInfo, create);
  WireWriter writer(frame, bytes);
  writer.write(bare, sizeof(std::uint32_t));
  for (std::uint32_t slot = 0u; slot < slots; slot++) {
      write_node(writer, VK_STRUCTURE_TYPE_DEVICE_PRIVATE_DATA_CREATE_INFO);
      writer.write_pod(std::uint32_t{4u});
  }
  writer.write_varint(0u);
  writer.write(bare + sizeof(std::uint32_t) + 1u, bare_length - sizeof(std::uint32_t) - 1u);
  CHECK_STATUS(writer.status(), av::Status::ok);
  return writer.offset(); }

bool device_decodes(const std::uint8_t *frame, std::size_t length)
{ static std::uint8_t              block[1u << 20];
  WireArena                         arena(block, sizeof block);
  WireReader                        reader(frame, length);
  const av::vkproto::HandleIdentity handles;
  VkDeviceCreateInfo                received = {};
  return av::vkproto::deserialize_VkDeviceCreateInfo(reader, handles, &received, arena); }

}  // namespace

/* However many structures a guest strings together, the host takes no more
 * than there are kinds of chain structure, in one loop: a hundred thousand of
 * the one that may repeat are refused, not walked down the host's stack. */
TEST(generated_vulkan_chains, a_chain_longer_than_the_kinds_of_structure_is_refused_without_recursing)
{ std::uint8_t two[frame_bytes] = {};
  CHECK(device_decodes(two, device_frame(two, sizeof two, 2u)));
  constexpr std::uint32_t hostile = 100000u;
  static std::uint8_t     frame[hostile * 16u];
  const std::size_t       length = device_frame(frame, sizeof frame, hostile);
  CHECK(!device_decodes(frame, length)); }

/* The type a structure is, is the one its place on the wire says: a root
 * sent as some other type is decoded as the type it is, and a chain
 * structure has no type of its own on the wire to lie with. */
TEST(generated_vulkan_chains, a_structure_is_the_type_its_place_names_not_the_one_sent)
{ std::uint8_t frame[frame_bytes] = {};
  const std::size_t length = features_frame(frame, [](WireWriter &writer) { write_vulkan_11(writer, VK_TRUE); },
                                             VK_STRUCTURE_TYPE_APPLICATION_INFO);
  std::uint8_t block[arena_bytes];
  VkPhysicalDeviceFeatures2 received = {};
  CHECK(host_decodes(frame, length, received, block));
  CHECK_EQ(received.sType, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
  CHECK(received.pNext != nullptr);
  if (received.pNext == nullptr) return;
  CHECK_EQ(static_cast<const VkBaseOutStructure *>(received.pNext)->sType,
           VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES); }

/* Decoded into a caller's own chain - the guest reading a reply - each
 * structure the reply carries lands in the caller's structure of that type,
 * and one the caller has none of is never spliced into its chain: the
 * application would hold a structure it never made. */
TEST(generated_vulkan_chains, a_reply_into_a_callers_chain_never_splices_a_structure_into_it)
{ VkPhysicalDeviceVulkan11Features host_eleven = {};
  host_eleven.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  host_eleven.multiview = VK_TRUE;
  VkPhysicalDeviceVulkan12Features host_twelve = {};
  host_twelve.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  host_twelve.pNext = &host_eleven;
  host_twelve.timelineSemaphore = VK_TRUE;
  VkPhysicalDeviceFeatures2 host = {};
  host.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  host.pNext = &host_twelve;
  std::uint8_t frame[frame_bytes] = {};
  const std::size_t length = encoded(frame, av::vkproto::serialize_VkPhysicalDeviceFeatures2, host);

  VkPhysicalDeviceVulkan12Features twelve = {};
  twelve.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  VkPhysicalDeviceFeatures2 features = {};
  features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  features.pNext = &twelve;
  std::uint8_t                      block[arena_bytes];
  WireArena                         arena(block, sizeof block);
  WireReader                        reader(frame, length);
  const av::vkproto::HandleIdentity handles;
  CHECK(av::vkproto::deserialize_VkPhysicalDeviceFeatures2(reader, handles, &features, arena));
  CHECK(features.pNext == &twelve);
  CHECK_EQ(twelve.timelineSemaphore, VK_TRUE);
  CHECK(twelve.pNext == nullptr); }
