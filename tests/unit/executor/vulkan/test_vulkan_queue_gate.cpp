#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/vulkan/vk_command_names.h"

#include <cstring>

namespace {

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
constexpr std::uint32_t offered_families = 5u;
constexpr std::uint32_t compute_family = 3u;
constexpr std::uint32_t graphics_family = 4u;
constexpr std::uint32_t far_family = 0x40000000u;

constexpr VkQueueFamilyProperties offered[offered_families] = {
    {universal, 1u, 0u, {1u, 1u, 1u}},
    {VK_QUEUE_VIDEO_DECODE_BIT_KHR, 1u, 0u, {1u, 1u, 1u}},
    {VK_QUEUE_TRANSFER_BIT, 1u, 0u, {1u, 1u, 1u}},
    {VK_QUEUE_COMPUTE_BIT, 1u, 0u, {1u, 1u, 1u}},
    {VK_QUEUE_GRAPHICS_BIT, 1u, 0u, {1u, 1u, 1u}},
};

struct QueueDriver {
    std::uint32_t queues_asked = 0u;
    std::uint32_t buffers_made = 0u;
    std::uint32_t images_made = 0u;
    std::uint32_t executes = 0u;
    std::uint32_t events_set = 0u;
};

QueueDriver queue_driver;

struct Rig : av::VulkanWireRig {
    Rig() : av::VulkanWireRig(offered, offered_families)
    {
        av::fake_vulkan = av::FakeVulkanDriver{};
        queue_driver = QueueDriver{};
        av::fake_vulkan.families = offered_families;
        for (std::uint32_t family = 0u; family < offered_families; family++)
            av::fake_vulkan.family_flags[family] = offered[family].queueFlags;
    }

    std::uint64_t recorder(std::uint32_t family) { return command_buffer(pool(family)); }

    // A draw or dispatch reaches the driver only with a pipeline of its kind bound.
    void bind_made(std::uint64_t recording, VkPipelineBindPoint point)
    { const auto host = reinterpret_cast<VkDevice>(device);
      VkPipelineShaderStageCreateInfo stage = {};
      stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      stage.module = reinterpret_cast<VkShaderModule>(std::uintptr_t{0x77});
      stage.pName = "main";
      VkPipeline pipeline = VK_NULL_HANDLE;
      if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) {
          stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
          VkGraphicsPipelineCreateInfo create = {};
          create.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
          create.stageCount = 1u;
          create.pStages = &stage;
          CHECK_EQ(static_cast<int>(backend().on_vkCreateGraphicsPipelines(host, VK_NULL_HANDLE, 1u, &create, nullptr,
                                                                            &pipeline)),
                   static_cast<int>(VK_SUCCESS));
      } else {
          stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
          VkComputePipelineCreateInfo create = {};
          create.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
          create.stage = stage;
          CHECK_EQ(static_cast<int>(backend().on_vkCreateComputePipelines(host, VK_NULL_HANDLE, 1u, &create, nullptr,
                                                                           &pipeline)),
                   static_cast<int>(VK_SUCCESS));
      }
      av::WireWriter writer = frame();
      writer.write_pod(recording);
      writer.write_pod(static_cast<std::uint32_t>(point));
      writer.write_pod(reinterpret_cast<std::uint64_t>(pipeline));
      CHECK(send(av::vkproto::kCmd_vkCmdBindPipeline, writer)); }

    bool barrier(std::uint64_t recording, std::uint32_t source, std::uint32_t destination)
    { av::WireWriter writer = frame();
      writer.write_pod(recording);
      writer.write_pod<VkPipelineStageFlags>(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
      writer.write_pod<VkPipelineStageFlags>(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
      writer.write_pod<VkDependencyFlags>(0u);
      writer.write_pod<std::uint32_t>(0u);
      writer.write_pod<std::uint32_t>(0u);
      writer.write_pod<std::uint32_t>(1u);
      VkImageMemoryBarrier image = {};
      image.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
      image.srcQueueFamilyIndex = source;
      image.dstQueueFamilyIndex = destination;
      image.image = reinterpret_cast<VkImage>(VulkanWireRig::image());
      image.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
      av::vkproto::serialize_VkImageMemoryBarrier(writer, identity(), image);
      return send(av::vkproto::kCmd_vkCmdPipelineBarrier, writer); }

    bool dependency(std::uint32_t command, std::uint64_t recording, std::uint32_t source, std::uint32_t destination)
    { av::WireWriter writer = frame();
      writer.write_pod(recording);
      if (command == av::vkproto::kCmd_vkCmdSetEvent2) writer.write_pod(event());
      if (command == av::vkproto::kCmd_vkCmdWaitEvents2) {
          writer.write_pod<std::uint32_t>(1u);
          writer.write_pod(event());
      }
      VkBufferMemoryBarrier2 transfer = {};
      transfer.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
      transfer.srcQueueFamilyIndex = source;
      transfer.dstQueueFamilyIndex = destination;
      transfer.buffer = reinterpret_cast<VkBuffer>(buffer());
      transfer.size = VK_WHOLE_SIZE;
      VkDependencyInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
      info.bufferMemoryBarrierCount = 1u;
      info.pBufferMemoryBarriers = &transfer;
      av::vkproto::serialize_VkDependencyInfo(writer, identity(), info);
      return send(command, writer); }

    std::uint64_t allocate(std::uint64_t from, std::uint32_t level)
    { av::WireWriter writer = frame();
      writer.write_pod(device);
      VkCommandBufferAllocateInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
      info.commandPool = reinterpret_cast<VkCommandPool>(from);
      std::memcpy(&info.level, &level, sizeof level);
      info.commandBufferCount = 1u;
      av::vkproto::serialize_VkCommandBufferAllocateInfo(writer, identity(), info);
      if (!send(av::vkproto::kCmd_vkAllocateCommandBuffers, writer) || result() != VK_SUCCESS) return 0u;
      return answered_handle(); }

    std::uint64_t secondary(std::uint32_t family) { return allocate(pool(family), VK_COMMAND_BUFFER_LEVEL_SECONDARY); }

    bool begin_inherited(std::uint64_t recording)
    { av::WireWriter writer = frame();
      writer.write_pod(recording);
      VkCommandBufferInheritanceInfo inherited = {};
      inherited.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
      VkCommandBufferBeginInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
      info.pInheritanceInfo = &inherited;
      av::vkproto::serialize_VkCommandBufferBeginInfo(writer, identity(), info);
      return send(av::vkproto::kCmd_vkBeginCommandBuffer, writer); }

    bool submit2(std::uint64_t on_queue, std::uint64_t recorded)
    { av::WireWriter writer = frame();
      writer.write_pod(on_queue);
      writer.write_pod<std::uint32_t>(1u);
      VkCommandBufferSubmitInfo named = {};
      named.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
      named.commandBuffer = reinterpret_cast<VkCommandBuffer>(recorded);
      VkSubmitInfo2 info = {};
      info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
      info.commandBufferInfoCount = 1u;
      info.pCommandBufferInfos = &named;
      av::vkproto::serialize_VkSubmitInfo2(writer, identity(), info);
      writer.write_pod<std::uint64_t>(0u);
      return send(av::vkproto::kCmd_vkQueueSubmit2, writer) && result() == VK_SUCCESS; }

    bool execute(std::uint64_t primary, std::uint64_t secondary)
    { av::WireWriter writer = frame();
      writer.write_pod(primary);
      writer.write_pod<std::uint32_t>(1u);
      writer.write_pod(secondary);
      return send(av::vkproto::kCmd_vkCmdExecuteCommands, writer); }

    std::int32_t shared(std::uint32_t command, const std::uint32_t *families, std::uint32_t count)
    { av::WireWriter writer = frame();
      writer.write_pod(device);
      if (command == av::vkproto::kCmd_vkCreateBuffer) {
          VkBufferCreateInfo create = {};
          create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
          create.size = 256u;
          create.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
          create.sharingMode = VK_SHARING_MODE_CONCURRENT;
          create.queueFamilyIndexCount = count;
          create.pQueueFamilyIndices = families;
          av::vkproto::serialize_VkBufferCreateInfo(writer, identity(), create);
      } else {
          VkImageCreateInfo create = {};
          create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
          create.imageType = VK_IMAGE_TYPE_2D;
          create.format = VK_FORMAT_R8G8B8A8_UNORM;
          create.extent = {16u, 16u, 1u};
          create.mipLevels = 1u;
          create.arrayLayers = 1u;
          create.samples = VK_SAMPLE_COUNT_1_BIT;
          create.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
          create.sharingMode = VK_SHARING_MODE_CONCURRENT;
          create.queueFamilyIndexCount = count;
          create.pQueueFamilyIndices = families;
          av::vkproto::serialize_VkImageCreateInfo(writer, identity(), create);
      }
      return send(command, writer) ? result() : static_cast<std::int32_t>(VK_ERROR_UNKNOWN); }
};

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice, uint32_t family, uint32_t index, VkQueue *queue)
{ queue_driver.queues_asked++;
  *queue = reinterpret_cast<VkQueue>(std::uintptr_t{0x9000u} + family * 0x100u + index * 0x10u); }

VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue2(VkDevice, const VkDeviceQueueInfo2 *info, VkQueue *queue)
{ queue_driver.queues_asked++;
  *queue = reinterpret_cast<VkQueue>(std::uintptr_t{0xA000u} + info->queueFamilyIndex * 0x100u + info->queueIndex * 0x10u); }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice, const VkBufferCreateInfo *, const VkAllocationCallbacks *,
                                              VkBuffer *buffer)
{ queue_driver.buffers_made++;
  *buffer = reinterpret_cast<VkBuffer>(av::fake_handle());
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo *, const VkAllocationCallbacks *,
                                             VkImage *image)
{ queue_driver.images_made++;
  *image = reinterpret_cast<VkImage>(av::fake_handle());
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateQueryPool(VkDevice, const VkQueryPoolCreateInfo *, const VkAllocationCallbacks *,
                                                 VkQueryPool *pool)
{
    *pool = reinterpret_cast<VkQueryPool>(av::fake_handle());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(VkDevice, VkQueryPool, const VkAllocationCallbacks *) {}

VKAPI_ATTR void VKAPI_CALL vkCmdExecuteCommands(VkCommandBuffer, uint32_t count, const VkCommandBuffer *)
{ queue_driver.executes += count; }

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo *info,
                                                        VkCommandBuffer *buffers)
{ for (uint32_t at = 0u; at < info->commandBufferCount; at++)
      buffers[at] = reinterpret_cast<VkCommandBuffer>(av::fake_handle());
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{ properties->properties = {}; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                         const VkGraphicsPipelineCreateInfo *,
                                                         const VkAllocationCallbacks *, VkPipeline *pipelines)
{ for (uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(av::fake_handle());
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateComputePipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                        const VkComputePipelineCreateInfo *,
                                                        const VkAllocationCallbacks *, VkPipeline *pipelines)
{ for (uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(av::fake_handle());
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) {}

VKAPI_ATTR void VKAPI_CALL vkCmdSetEvent2(VkCommandBuffer, VkEvent, const VkDependencyInfo *)
{ queue_driver.events_set++; }

}

TEST(vulkan_queue_gate, the_registry_names_the_queues_each_command_may_be_recorded_for)
{ CHECK_EQ(av::vkproto::command_queues(av::vkproto::kCmd_vkCmdFillBuffer), 7u);
  CHECK_EQ(av::vkproto::command_queues(av::vkproto::kCmd_vkCmdDraw), 1u);
  CHECK_EQ(av::vkproto::command_queues(av::vkproto::kCmd_vkCmdDispatch), 2u);
  CHECK_EQ(av::vkproto::command_queues(av::vkproto::kCmd_vkCreateDevice), 0u); }

TEST(vulkan_queue_gate, a_fill_recorded_on_a_video_decode_command_buffer_is_refused_and_loses_the_context)
{ Rig rig;
  const std::uint64_t video = rig.recorder(1u);
  CHECK(video != 0u);
  CHECK(!rig.backend().lost());
  CHECK(rig.fill(video, rig.buffer()));
  CHECK_EQ(av::fake_vulkan.fills, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_queue_gate, a_fill_on_a_graphics_compute_or_transfer_command_buffer_reaches_the_driver)
{ Rig rig;
  const std::uint64_t target = rig.buffer();
  CHECK(rig.fill(rig.recorder(0u), target));
  CHECK(rig.fill(rig.recorder(2u), target));
  CHECK(rig.fill(rig.recorder(3u), target));
  CHECK(rig.fill(rig.recorder(4u), target));
  CHECK_EQ(av::fake_vulkan.fills, 4u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_queue_gate, a_draw_needs_a_graphics_family_and_a_dispatch_a_compute_family)
{ Rig rig;
  const std::uint64_t transfer = rig.recorder(2u);
  const std::uint64_t compute = rig.recorder(3u);
  const std::uint64_t graphics = rig.recorder(4u);
  CHECK(rig.draw(compute));
  CHECK_EQ(av::fake_vulkan.draws, 0u);
  CHECK(rig.backend().lost());
  Rig again;
  CHECK(again.dispatch(again.recorder(2u)));
  CHECK_EQ(av::fake_vulkan.dispatches, 0u);
  CHECK(again.backend().lost());
  Rig fine;
  const std::uint64_t drawing = fine.recorder(4u);
  const std::uint64_t dispatching = fine.recorder(3u);
  fine.bind_made(drawing, VK_PIPELINE_BIND_POINT_GRAPHICS);
  fine.bind_made(dispatching, VK_PIPELINE_BIND_POINT_COMPUTE);
  CHECK(fine.draw(drawing));
  CHECK(fine.dispatch(dispatching));
  CHECK_EQ(av::fake_vulkan.draws, 1u);
  CHECK_EQ(av::fake_vulkan.dispatches, 1u);
  CHECK(!fine.backend().lost());
  static_cast<void>(transfer);
  static_cast<void>(graphics); }

TEST(vulkan_queue_gate, a_query_reset_is_refused_on_a_transfer_only_command_buffer)
{ Rig rig;
  const std::uint64_t queries = rig.make(rig.device, av::vkproto::HandleKind::query_pool);
  CHECK(rig.reset_queries(rig.recorder(2u), queries));
  CHECK_EQ(av::fake_vulkan.query_resets, 0u);
  CHECK(rig.backend().lost());
  Rig fine;
  CHECK(fine.reset_queries(fine.recorder(3u), fine.query_pool(VK_QUERY_TYPE_OCCLUSION, 1u)));
  CHECK_EQ(av::fake_vulkan.query_resets, 1u);
  CHECK(!fine.backend().lost()); }

TEST(vulkan_queue_gate, a_pool_for_a_family_the_device_does_not_have_is_refused_before_the_driver_is_asked)
{ Rig rig;
  CHECK_EQ(rig.pool(5u), 0u);
  CHECK_EQ(rig.pool(900u), 0u);
  CHECK_EQ(av::fake_vulkan.pools_made, 0u);
  CHECK(rig.pool(4u) != 0u);
  CHECK_EQ(av::fake_vulkan.pools_made, 1u); }

TEST(vulkan_queue_gate, a_command_on_a_destroyed_pool_s_buffer_never_reaches_the_driver)
{ Rig rig;
  const std::uint64_t pool = rig.pool(0u);
  const std::uint64_t recorder = rig.command_buffer(pool);
  av::WireWriter writer = rig.frame();
  writer.write_pod(rig.device);
  writer.write_pod(pool);
  CHECK(rig.send(av::vkproto::kCmd_vkDestroyCommandPool, writer));
  CHECK(!rig.fill(recorder, rig.buffer()));
  CHECK_EQ(av::fake_vulkan.fills, 0u); }

TEST(vulkan_queue_gate, a_command_buffer_of_a_pool_the_backend_never_saw_made_is_refused)
{ Rig rig;
  const std::uint64_t stranger = rig.make(rig.device, av::vkproto::HandleKind::command_pool);
  CHECK(rig.fill(rig.command_buffer(stranger), rig.buffer()));
  CHECK_EQ(av::fake_vulkan.fills, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_queue_gate, a_pool_on_a_device_with_no_physical_device_is_refused_before_the_driver_is_asked)
{ Rig rig;
  const std::uint64_t orphan = rig.make(0u, av::vkproto::HandleKind::device);
  CHECK_EQ(rig.pool(0u, orphan), 0u);
  CHECK_EQ(av::fake_vulkan.pools_made, 0u); }

TEST(vulkan_queue_gate, the_rig_s_device_knows_its_families)
{ Rig rig;
  CHECK(rig.families_known()); }

TEST(vulkan_queue_gate, a_queue_is_handed_out_only_for_a_family_and_index_the_device_was_created_with)
{ Rig rig;
  CHECK(rig.device_queue(compute_family, 0u) != 0u);
  CHECK_EQ(queue_driver.queues_asked, 1u);
  CHECK(!rig.backend().lost());
  const std::uint32_t refused[][2] = {{offered_families, 0u}, {9u, 0u}, {far_family, 0u}, {compute_family, 1u}};
  for (const auto &asked : refused) {
      Rig other;
      CHECK_EQ(other.device_queue(asked[0], asked[1]), 0u);
      CHECK_EQ(queue_driver.queues_asked, 0u);
      CHECK(other.backend().lost());
  } }

TEST(vulkan_queue_gate, a_queue_asked_for_with_flags_it_was_not_created_with_is_refused)
{ Rig rig;
  CHECK(rig.device_queue2(graphics_family, 0u, 0u) != 0u);
  CHECK_EQ(queue_driver.queues_asked, 1u);
  CHECK(!rig.backend().lost());
  Rig protected_queue;
  CHECK_EQ(protected_queue.device_queue2(graphics_family, 0u, VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT), 0u);
  CHECK_EQ(queue_driver.queues_asked, 0u);
  CHECK(protected_queue.backend().lost());
  Rig far;
  CHECK_EQ(far.device_queue2(far_family, 0u, 0u), 0u);
  CHECK_EQ(queue_driver.queues_asked, 0u);
  CHECK(far.backend().lost()); }

// The queue handed back is cleared before a refusal, so a caller never keeps a value it passed in as if it were a queue.
TEST(vulkan_queue_gate, on_vkGetDeviceQueue2_clears_the_queue_it_refuses_and_fills_the_one_it_admits)
{ VkDeviceQueueInfo2 info = {};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_INFO_2;
  info.queueFamilyIndex = far_family;
  const auto stale = reinterpret_cast<VkQueue>(std::uintptr_t{0x5eed});
  Rig refused;
  VkQueue queue = stale;
  refused.backend().on_vkGetDeviceQueue2(reinterpret_cast<VkDevice>(av::VulkanWireRig::device), &info, &queue);
  CHECK(queue == VK_NULL_HANDLE);
  CHECK_EQ(queue_driver.queues_asked, 0u);
  CHECK(refused.backend().lost());
  Rig admitted;
  info.queueFamilyIndex = graphics_family;
  queue = stale;
  admitted.backend().on_vkGetDeviceQueue2(reinterpret_cast<VkDevice>(av::VulkanWireRig::device), &info, &queue);
  CHECK(queue != VK_NULL_HANDLE && queue != stale);
  CHECK_EQ(queue_driver.queues_asked, 1u);
  CHECK(!admitted.backend().lost()); }

TEST(vulkan_queue_gate, a_graphics_command_buffer_submitted_to_a_compute_queue_never_reaches_the_driver)
{ Rig rig;
  const std::uint64_t compute = rig.device_queue(compute_family, 0u);
  CHECK(compute != 0u);
  CHECK(!rig.submit(compute, rig.recorder(graphics_family), rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 0u);
  CHECK(rig.backend().lost());
  Rig fine;
  const std::uint64_t own = fine.device_queue(compute_family, 0u);
  CHECK(fine.submit(own, fine.recorder(compute_family), fine.fence()));
  CHECK(fine.submit(fine.queue, fine.recorder(0u), fine.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 2u);
  CHECK(!fine.backend().lost()); }

TEST(vulkan_queue_gate, a_command_buffer_of_a_pool_the_backend_never_saw_made_is_never_submitted)
{ Rig rig;
  const std::uint64_t stranger = rig.make(rig.device, av::vkproto::HandleKind::command_pool);
  CHECK(!rig.submit(rig.queue, rig.command_buffer(stranger), rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_queue_gate, a_secondary_of_another_family_than_its_primary_is_never_executed)
{ Rig rig;
  CHECK(rig.execute(rig.recorder(graphics_family), rig.secondary(compute_family)));
  CHECK_EQ(queue_driver.executes, 0u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("of another queue family than its primary's was executed"));
  Rig fine;
  CHECK(fine.execute(fine.recorder(graphics_family), fine.secondary(graphics_family)));
  CHECK_EQ(queue_driver.executes, 1u);
  CHECK(!fine.backend().lost()); }

TEST(vulkan_queue_gate, a_command_buffer_is_held_as_the_level_it_was_allocated_at_and_still_records)
{ Rig rig;
  const std::uint64_t primary = rig.allocate(rig.pool(0u), VK_COMMAND_BUFFER_LEVEL_PRIMARY);
  const std::uint64_t secondary = rig.secondary(0u);
  CHECK(primary != 0u);
  CHECK(secondary != 0u);
  CHECK(rig.backend().knows_handle(primary, av::VulkanObjectKind::command_buffer));
  CHECK(!rig.backend().knows_handle(primary, av::VulkanObjectKind::secondary_command_buffer));
  CHECK(rig.backend().knows_handle(secondary, av::VulkanObjectKind::secondary_command_buffer));
  CHECK(!rig.backend().knows_handle(secondary, av::VulkanObjectKind::command_buffer));
  CHECK(rig.fill(secondary, rig.buffer()));
  CHECK_EQ(av::fake_vulkan.fills, 1u);
  CHECK(!rig.backend().lost());
  Rig video;
  CHECK(video.fill(video.secondary(1u), video.buffer()));
  CHECK_EQ(av::fake_vulkan.fills, 0u);
  CHECK(video.backend().lost()); }

TEST(vulkan_queue_gate, a_level_the_enum_does_not_list_is_read_as_a_number_and_held_as_a_primary)
{ Rig rig;
  const std::uint64_t odd = rig.allocate(rig.pool(0u), 0x80000000u);
  CHECK(odd != 0u);
  CHECK(rig.backend().knows_handle(odd, av::VulkanObjectKind::command_buffer));
  CHECK(rig.execute(rig.recorder(0u), odd));
  CHECK_EQ(queue_driver.executes, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_queue_gate, a_secondary_command_buffer_submitted_to_a_queue_never_reaches_the_driver)
{ Rig rig;
  CHECK(!rig.submit(rig.queue, rig.secondary(0u), rig.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 0u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("a secondary command buffer was submitted to a queue"));
  Rig second;
  CHECK(!second.submit2(second.queue, second.secondary(0u)));
  CHECK(second.backend().lost());
  CHECK(second.sink().holding("a secondary command buffer was submitted to a queue"));
  Rig fine;
  CHECK(fine.submit(fine.queue, fine.allocate(fine.pool(0u), VK_COMMAND_BUFFER_LEVEL_PRIMARY), fine.fence()));
  CHECK_EQ(av::fake_vulkan.submits, 1u);
  CHECK(!fine.backend().lost()); }

TEST(vulkan_queue_gate, a_primary_or_the_recording_buffer_itself_is_never_executed_as_a_secondary)
{ Rig rig;
  const std::uint64_t primary = rig.recorder(graphics_family);
  CHECK(rig.execute(primary, primary));
  CHECK_EQ(queue_driver.executes, 0u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("or the recording one itself, was executed as a secondary"));
  Rig other;
  CHECK(other.execute(other.recorder(graphics_family), other.recorder(graphics_family)));
  CHECK_EQ(queue_driver.executes, 0u);
  CHECK(other.backend().lost());
  Rig nested;
  const std::uint64_t outer = nested.secondary(graphics_family);
  CHECK(nested.execute(outer, nested.secondary(graphics_family)));
  CHECK_EQ(queue_driver.executes, 0u);
  CHECK(nested.backend().lost());
  CHECK(nested.sink().holding("a secondary command buffer executed other command buffers")); }

TEST(vulkan_queue_gate, a_secondary_begun_with_nothing_to_inherit_never_reaches_the_driver)
{ Rig rig;
  CHECK(rig.begin(rig.secondary(0u)));
  CHECK_EQ(rig.result(), static_cast<std::int32_t>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("a secondary command buffer was begun with nothing to inherit"));
  Rig fine;
  CHECK(fine.begin(fine.recorder(0u)));
  CHECK_EQ(fine.result(), static_cast<std::int32_t>(VK_SUCCESS));
  CHECK(fine.begin_inherited(fine.secondary(0u)));
  CHECK_EQ(fine.result(), static_cast<std::int32_t>(VK_SUCCESS));
  CHECK(!fine.backend().lost()); }

TEST(vulkan_queue_gate, a_barrier_transferring_to_or_from_a_family_the_device_does_not_offer_never_reaches_the_driver)
{ const std::uint32_t refused[][2] = {{5u, 0u}, {0u, offered_families}, {far_family, far_family}};
  for (const auto &transfer : refused) {
      Rig rig;
      CHECK(rig.barrier(rig.recorder(0u), transfer[0], transfer[1]));
      CHECK_EQ(av::fake_vulkan.barriers_recorded, 0u);
      CHECK(rig.backend().lost());
  }
  Rig fine;
  const std::uint64_t kept = fine.recorder(0u);
  CHECK(fine.barrier(kept, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED));
  CHECK(fine.barrier(kept, compute_family, 0u));
  CHECK(fine.barrier(kept, 0u, VK_QUEUE_FAMILY_EXTERNAL));
  CHECK(fine.barrier(kept, VK_QUEUE_FAMILY_FOREIGN_EXT, 0u));
  CHECK_EQ(av::fake_vulkan.barriers_recorded, 4u);
  CHECK(!fine.backend().lost()); }

TEST(vulkan_queue_gate, a_sync2_dependency_naming_a_family_the_device_does_not_offer_never_reaches_the_driver)
{ const std::uint32_t commands[] = {av::vkproto::kCmd_vkCmdPipelineBarrier2, av::vkproto::kCmd_vkCmdSetEvent2,
                                    av::vkproto::kCmd_vkCmdWaitEvents2};
  for (const std::uint32_t command : commands) {
      Rig rig;
      CHECK(rig.dependency(command, rig.recorder(0u), 0u, far_family));
      CHECK_EQ(av::fake_vulkan.barriers2_recorded, 0u);
      CHECK_EQ(queue_driver.events_set, 0u);
      CHECK(rig.backend().lost());
  }
  Rig fine;
  const std::uint64_t kept = fine.recorder(0u);
  CHECK(fine.dependency(av::vkproto::kCmd_vkCmdPipelineBarrier2, kept, compute_family, 0u));
  CHECK(fine.dependency(av::vkproto::kCmd_vkCmdSetEvent2, kept, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED));
  CHECK(fine.dependency(av::vkproto::kCmd_vkCmdWaitEvents2, kept, 0u, compute_family));
  CHECK_EQ(av::fake_vulkan.barriers2_recorded, 2u);
  CHECK_EQ(queue_driver.events_set, 1u);
  CHECK(!fine.backend().lost()); }

TEST(vulkan_queue_gate, a_buffer_or_image_shared_with_a_family_the_device_does_not_offer_is_never_made)
{ const std::uint32_t far[2] = {0u, far_family};
  const std::uint32_t twice[2] = {compute_family, compute_family};
  const std::uint32_t lone[1] = {0u};
  const std::uint32_t commands[] = {av::vkproto::kCmd_vkCreateBuffer, av::vkproto::kCmd_vkCreateImage};
  for (const std::uint32_t command : commands) {
      Rig rig;
      CHECK(rig.shared(command, far, 2u) != VK_SUCCESS);
      CHECK(rig.backend().lost());
      Rig again;
      CHECK(again.shared(command, twice, 2u) != VK_SUCCESS);
      Rig single;
      CHECK(single.shared(command, lone, 1u) != VK_SUCCESS);
      CHECK_EQ(queue_driver.buffers_made + queue_driver.images_made, 0u);
  }
  Rig fine;
  const std::uint32_t pair[2] = {0u, compute_family};
  CHECK_EQ(fine.shared(av::vkproto::kCmd_vkCreateBuffer, pair, 2u), static_cast<std::int32_t>(VK_SUCCESS));
  CHECK_EQ(queue_driver.buffers_made, 1u);
  CHECK(!fine.backend().lost()); }
