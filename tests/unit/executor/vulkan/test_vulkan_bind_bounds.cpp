#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

using HandleKind = av::vkproto::HandleKind;

namespace {

struct BindDriver {
    std::uint64_t next = 0x40000u;
    std::uint32_t set_binds = 0u;
    std::uint32_t vertex_binds = 0u;
    std::uint32_t feedback = 0u;
    std::uint32_t updates = 0u;
};

BindDriver binds;

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;

template <typename H>
H as_handle(std::uint64_t raw)
{ H handle = VK_NULL_HANDLE;
  std::memcpy(&handle, &raw, sizeof handle);
  return handle; }

template <typename H>
std::uint64_t as_wire(H handle)
{ std::uint64_t raw = 0u;
  std::memcpy(&raw, &handle, sizeof handle);
  return raw; }

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{
    properties->properties = {};
    properties->properties.limits.maxBoundDescriptorSets = 4u;
    properties->properties.limits.maxDescriptorSetUniformBuffersDynamic = 8u;
    properties->properties.limits.maxDescriptorSetStorageBuffersDynamic = 4u;
    properties->properties.limits.maxVertexInputBindings = 32u;
    for (auto *link = static_cast<VkBaseOutStructure *>(properties->pNext); link != nullptr; link = link->pNext) {
        if (link->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_PROPERTIES_EXT) continue;
        reinterpret_cast<VkPhysicalDeviceTransformFeedbackPropertiesEXT *>(link)->maxTransformFeedbackBuffers = 4u;
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo *,
                                                           const VkAllocationCallbacks *, VkDescriptorSetLayout *out)
{
    binds.next += 0x100u;
    *out = as_handle<VkDescriptorSetLayout>(binds.next);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkGetDescriptorSetLayoutSupport(VkDevice, const VkDescriptorSetLayoutCreateInfo *,
                                                           VkDescriptorSetLayoutSupport *support)
{
    support->supported = VK_TRUE;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo *,
                                                      const VkAllocationCallbacks *, VkPipelineLayout *out)
{
    binds.next += 0x100u;
    *out = as_handle<VkPipelineLayout>(binds.next);
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo *info,
                                                        VkDescriptorSet *sets)
{
    for (std::uint32_t index = 0u; index < info->descriptorSetCount; index++) {
        binds.next += 0x100u;
        sets[index] = as_handle<VkDescriptorSet>(binds.next);
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t,
                                                   uint32_t, const VkDescriptorSet *, uint32_t, const uint32_t *)
{
    binds.set_binds++;
}

VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, uint32_t, const VkWriteDescriptorSet *, uint32_t,
                                                  const VkCopyDescriptorSet *)
{
    binds.updates++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers(VkCommandBuffer, uint32_t, uint32_t, const VkBuffer *,
                                                  const VkDeviceSize *)
{
    binds.vertex_binds++;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers2(VkCommandBuffer, uint32_t, uint32_t, const VkBuffer *,
                                                   const VkDeviceSize *, const VkDeviceSize *, const VkDeviceSize *)
{
    binds.vertex_binds++;
}

static VKAPI_ATTR void VKAPI_CALL fake_sets2(VkCommandBuffer, const VkBindDescriptorSetsInfo *)
{
    binds.set_binds++;
}

static VKAPI_ATTR void VKAPI_CALL fake_feedback_bind(VkCommandBuffer, uint32_t, uint32_t, const VkBuffer *,
                                                     const VkDeviceSize *, const VkDeviceSize *)
{
    binds.feedback++;
}

static VKAPI_ATTR void VKAPI_CALL fake_feedback_span(VkCommandBuffer, uint32_t, uint32_t, const VkBuffer *,
                                                     const VkDeviceSize *)
{
    binds.feedback++;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{
    struct Entry {
        const char        *name;
        PFN_vkVoidFunction function;
    };
    const Entry entries[] = {
        {"vkCmdBindDescriptorSets2KHR", reinterpret_cast<PFN_vkVoidFunction>(&fake_sets2)},
        {"vkCmdBindVertexBuffers2EXT", reinterpret_cast<PFN_vkVoidFunction>(&vkCmdBindVertexBuffers2)},
        {"vkCmdBindTransformFeedbackBuffersEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_feedback_bind)},
        {"vkCmdBeginTransformFeedbackEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_feedback_span)},
        {"vkCmdEndTransformFeedbackEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_feedback_span)},
    };
    for (const Entry &entry : entries)
        if (std::strcmp(name, entry.name) == 0) return entry.function;
    return nullptr;
}

}

namespace {

struct Rig : av::VulkanWireRig {
    Rig()
    {
        av::fake_vulkan = av::FakeVulkanDriver{};
        av::fake_vulkan.families = 1u;
        av::fake_vulkan.family_flags[0] = universal;
        binds = BindDriver{};
        CHECK(serve_device());
        recorder = as_handle<VkCommandBuffer>(command_buffer(pool(0u)));
        descriptors = make(device, HandleKind::descriptor_pool);
    }

    VkDevice host() const { return as_handle<VkDevice>(device); }

    VkDescriptorSetLayout layout_of(VkDescriptorType type, std::uint32_t count)
    {
        VkDescriptorSetLayoutBinding named = {};
        named.descriptorType = type;
        named.descriptorCount = count;
        named.stageFlags = VK_SHADER_STAGE_ALL;
        VkDescriptorSetLayoutCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        create.bindingCount = 1u;
        create.pBindings = &named;
        VkDescriptorSetLayout made = VK_NULL_HANDLE;
        CHECK_EQ(static_cast<int>(backend().on_vkCreateDescriptorSetLayout(host(), &create, nullptr, &made)),
                 static_cast<int>(VK_SUCCESS));
        known(device, HandleKind::descriptor_set_layout, as_wire(made));
        return made;
    }

    VkDescriptorSet set_of(VkDescriptorSetLayout layout)
    {
        VkDescriptorSetAllocateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        info.descriptorPool = as_handle<VkDescriptorPool>(descriptors);
        info.descriptorSetCount = 1u;
        info.pSetLayouts = &layout;
        VkDescriptorSet made = VK_NULL_HANDLE;
        CHECK_EQ(static_cast<int>(backend().on_vkAllocateDescriptorSets(host(), &info, &made)),
                 static_cast<int>(VK_SUCCESS));
        known(descriptors, HandleKind::descriptor_set, as_wire(made));
        return made;
    }

    VkResult try_pipeline(const VkDescriptorSetLayout *layouts, std::uint32_t count, VkPipelineLayout &made)
    {
        VkPipelineLayoutCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        create.setLayoutCount = count;
        create.pSetLayouts = layouts;
        made = VK_NULL_HANDLE;
        return backend().on_vkCreatePipelineLayout(host(), &create, nullptr, &made);
    }

    VkPipelineLayout pipeline_of(const VkDescriptorSetLayout *layouts, std::uint32_t count)
    {
        VkPipelineLayout made = VK_NULL_HANDLE;
        CHECK_EQ(static_cast<int>(try_pipeline(layouts, count, made)), static_cast<int>(VK_SUCCESS));
        return made;
    }

    VkCommandBuffer recorder = VK_NULL_HANDLE;
    std::uint64_t   descriptors = 0u;
};

}

namespace {

void bind(Rig &rig, VkPipelineLayout layout, std::uint32_t first, const VkDescriptorSet *sets, std::uint32_t count,
          std::uint32_t offsets)
{ const std::uint32_t values[16] = {};
  rig.backend().on_vkCmdBindDescriptorSets(rig.recorder, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, first, count, sets,
                                           offsets, values); }

}

TEST(vulkan_bind_bounds, sets_bound_inside_their_layout_with_their_dynamic_offsets_reach_the_driver)
{ Rig rig;
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkDescriptorSetLayout dynamic = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3u);
  const VkDescriptorSetLayout layouts[2] = {plain, dynamic};
  const VkPipelineLayout layout = rig.pipeline_of(layouts, 2u);
  const VkDescriptorSet sets[2] = {rig.set_of(plain), rig.set_of(dynamic)};
  bind(rig, layout, 0u, sets, 2u, 3u);
  bind(rig, layout, 1u, sets + 1, 1u, 3u);
  bind(rig, layout, 0u, sets, 1u, 0u);
  const VkDescriptorSet skipped[2] = {VK_NULL_HANDLE, sets[1]};
  bind(rig, layout, 0u, skipped, 2u, 3u);
  CHECK_EQ(binds.set_binds, 4u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_bind_bounds, a_set_bound_past_its_pipeline_layout_never_reaches_the_driver)
{ Rig rig;
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkPipelineLayout layout = rig.pipeline_of(&plain, 1u);
  const VkDescriptorSet set = rig.set_of(plain);
  bind(rig, layout, 0x01000000u, &set, 1u, 0u);
  CHECK_EQ(binds.set_binds, 0u);
  CHECK(rig.backend().lost());
  Rig next;
  const VkDescriptorSetLayout again = next.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkDescriptorSet sets[2] = {next.set_of(again), next.set_of(again)};
  bind(next, next.pipeline_of(&again, 1u), 0u, sets, 2u, 0u);
  CHECK_EQ(binds.set_binds, 0u);
  CHECK(next.backend().lost()); }

TEST(vulkan_bind_bounds, a_set_of_another_layout_or_another_count_of_dynamic_offsets_never_reaches_the_driver)
{ Rig rig;
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkDescriptorSetLayout dynamic = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3u);
  const VkDescriptorSet foreign = rig.set_of(dynamic);
  bind(rig, rig.pipeline_of(&plain, 1u), 0u, &foreign, 1u, 3u);
  CHECK_EQ(binds.set_binds, 0u);
  CHECK(rig.backend().lost());
  Rig short_offsets;
  const VkDescriptorSetLayout eight = short_offsets.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 8u);
  const VkDescriptorSet set = short_offsets.set_of(eight);
  const VkPipelineLayout layout = short_offsets.pipeline_of(&eight, 1u);
  bind(short_offsets, layout, 0u, &set, 1u, 0u);
  CHECK(short_offsets.backend().lost());
  Rig long_offsets;
  const VkDescriptorSetLayout storage = long_offsets.layout_of(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 2u);
  const VkDescriptorSet held = long_offsets.set_of(storage);
  bind(long_offsets, long_offsets.pipeline_of(&storage, 1u), 0u, &held, 1u, 3u);
  CHECK(long_offsets.backend().lost());
  Rig no_values;
  const VkDescriptorSetLayout one = no_values.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1u);
  const VkDescriptorSet named = no_values.set_of(one);
  no_values.backend().on_vkCmdBindDescriptorSets(no_values.recorder, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                                 no_values.pipeline_of(&one, 1u), 0u, 1u, &named, 1u, nullptr);
  CHECK(no_values.backend().lost());
  CHECK_EQ(binds.set_binds, 0u); }

TEST(vulkan_bind_bounds, on_vkCmdBindDescriptorSets2KHR_checks_its_layout_or_the_layout_it_chains)
{ Rig rig;
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkDescriptorSet set = rig.set_of(plain);
  VkBindDescriptorSetsInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_BIND_DESCRIPTOR_SETS_INFO;
  info.stageFlags = VK_SHADER_STAGE_ALL;
  info.layout = rig.pipeline_of(&plain, 1u);
  info.descriptorSetCount = 1u;
  info.pDescriptorSets = &set;
  rig.backend().on_vkCmdBindDescriptorSets2KHR(rig.recorder, &info);
  VkPipelineLayoutCreateInfo chained = {};
  chained.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  chained.setLayoutCount = 1u;
  chained.pSetLayouts = &plain;
  info.layout = VK_NULL_HANDLE;
  info.pNext = &chained;
  rig.backend().on_vkCmdBindDescriptorSets2KHR(rig.recorder, &info);
  CHECK_EQ(binds.set_binds, 2u);
  CHECK(!rig.backend().lost());
  info.firstSet = 1u;
  rig.backend().on_vkCmdBindDescriptorSets2KHR(rig.recorder, &info);
  CHECK_EQ(binds.set_binds, 2u);
  CHECK(rig.backend().lost());
  Rig unchained;
  const VkDescriptorSetLayout bare = unchained.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkDescriptorSet loose = unchained.set_of(bare);
  info.firstSet = 0u;
  info.pNext = nullptr;
  info.pDescriptorSets = &loose;
  unchained.backend().on_vkCmdBindDescriptorSets2KHR(unchained.recorder, &info);
  CHECK_EQ(binds.set_binds, 0u);
  CHECK(unchained.backend().lost()); }

TEST(vulkan_bind_bounds, a_pipeline_layout_with_more_sets_or_dynamic_buffers_than_the_device_binds_is_refused)
{ Rig rig;
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkDescriptorSetLayout five[5] = {plain, plain, plain, plain, plain};
  VkPipelineLayout made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.try_pipeline(five, 4u, made)), static_cast<int>(VK_SUCCESS));
  CHECK(made != VK_NULL_HANDLE);
  CHECK_EQ(static_cast<int>(rig.try_pipeline(five, 5u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK(made == VK_NULL_HANDLE);
  const VkDescriptorSetLayout uniforms = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 9u);
  CHECK_EQ(static_cast<int>(rig.try_pipeline(&uniforms, 1u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  const VkDescriptorSetLayout storage = rig.layout_of(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 3u);
  const VkDescriptorSetLayout two[2] = {storage, storage};
  CHECK_EQ(static_cast<int>(rig.try_pipeline(two, 2u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(static_cast<int>(rig.try_pipeline(two, 1u, made)), static_cast<int>(VK_SUCCESS));
  const VkDescriptorSetLayout gap[2] = {VK_NULL_HANDLE, storage};
  CHECK_EQ(static_cast<int>(rig.try_pipeline(gap, 2u, made)), static_cast<int>(VK_SUCCESS));
  CHECK(rig.sink().holding("a layout holds more sets, dynamic buffers or push constants than the device binds")); }

TEST(vulkan_bind_bounds, vertex_buffers_bound_past_the_device_bindings_never_reach_the_driver)
{ Rig rig;
  const VkBuffer     buffers[2] = {};
  const VkDeviceSize offsets[2] = {};
  rig.backend().on_vkCmdBindVertexBuffers(rig.recorder, 30u, 2u, buffers, offsets);
  rig.backend().on_vkCmdBindVertexBuffers2(rig.recorder, 0u, 1u, buffers, offsets, nullptr, nullptr);
  rig.backend().on_vkCmdBindVertexBuffers2EXT(rig.recorder, 31u, 1u, buffers, offsets, nullptr, nullptr);
  CHECK_EQ(binds.vertex_binds, 3u);
  CHECK(!rig.backend().lost());
  rig.backend().on_vkCmdBindVertexBuffers(rig.recorder, 0x00800000u, 1u, buffers, offsets);
  CHECK_EQ(binds.vertex_binds, 3u);
  CHECK(rig.backend().lost());
  Rig second;
  second.backend().on_vkCmdBindVertexBuffers2(second.recorder, 31u, 2u, buffers, offsets, nullptr, nullptr);
  CHECK(second.backend().lost());
  Rig third;
  third.backend().on_vkCmdBindVertexBuffers2EXT(third.recorder, 32u, 1u, buffers, offsets, nullptr, nullptr);
  CHECK(third.backend().lost());
  CHECK_EQ(binds.vertex_binds, 0u); }

TEST(vulkan_bind_bounds, transform_feedback_ranges_past_the_device_buffers_never_reach_the_driver)
{ Rig rig;
  const VkBuffer     held = as_handle<VkBuffer>(rig.buffer());
  const VkBuffer     buffers[4] = {held, held, held, held};
  const VkDeviceSize offsets[4] = {};
  rig.backend().on_vkCmdBindTransformFeedbackBuffersEXT(rig.recorder, 0u, 4u, buffers, offsets, nullptr);
  rig.backend().on_vkCmdBeginTransformFeedbackEXT(rig.recorder, 3u, 1u, nullptr, nullptr);
  rig.backend().on_vkCmdEndTransformFeedbackEXT(rig.recorder, 0u, 0u, nullptr, nullptr);
  CHECK_EQ(binds.feedback, 3u);
  CHECK(!rig.backend().lost());
  rig.backend().on_vkCmdBindTransformFeedbackBuffersEXT(rig.recorder, 1000u, 1u, buffers, offsets, nullptr);
  CHECK_EQ(binds.feedback, 3u);
  CHECK(rig.backend().lost());
  Rig begun;
  begun.backend().on_vkCmdBeginTransformFeedbackEXT(begun.recorder, 2u, 3u, buffers, offsets);
  CHECK(begun.backend().lost());
  Rig ended;
  ended.backend().on_vkCmdEndTransformFeedbackEXT(ended.recorder, 4u, 1u, buffers, offsets);
  CHECK(ended.backend().lost());
  CHECK_EQ(binds.feedback, 0u); }

TEST(vulkan_bind_bounds, a_vertex_feedback_or_counter_buffer_bound_past_its_end_never_reaches_the_driver)
{ Rig rig;
  const VkBuffer     buffers[2] = {as_handle<VkBuffer>(rig.buffer()), VK_NULL_HANDLE};
  const VkDeviceSize inside[2] = {av::VulkanWireRig::buffer_bytes - 4u, 0u};
  const VkDeviceSize past[2] = {av::VulkanWireRig::buffer_bytes, 0u};
  const VkDeviceSize sizes[2] = {4u, VK_WHOLE_SIZE};
  rig.backend().on_vkCmdBindVertexBuffers(rig.recorder, 0u, 2u, buffers, inside);
  rig.backend().on_vkCmdBindVertexBuffers2(rig.recorder, 0u, 2u, buffers, inside, sizes, nullptr);
  rig.backend().on_vkCmdBindTransformFeedbackBuffersEXT(rig.recorder, 0u, 1u, buffers, inside, sizes);
  rig.backend().on_vkCmdBeginTransformFeedbackEXT(rig.recorder, 0u, 2u, buffers, inside);
  rig.backend().on_vkCmdEndTransformFeedbackEXT(rig.recorder, 0u, 2u, buffers, nullptr);
  CHECK_EQ(binds.vertex_binds, 2u);
  CHECK_EQ(binds.feedback, 3u);
  CHECK(!rig.backend().lost());
  rig.backend().on_vkCmdBindVertexBuffers(rig.recorder, 0u, 1u, buffers, past);
  CHECK_EQ(binds.vertex_binds, 2u);
  CHECK(rig.backend().lost());
  Rig unbound;
  unbound.backend().on_vkCmdBindTransformFeedbackBuffersEXT(unbound.recorder, 0u, 2u, buffers, inside, nullptr);
  CHECK(unbound.backend().lost());
  Rig counted;
  const VkBuffer counter = as_handle<VkBuffer>(counted.buffer());
  counted.backend().on_vkCmdEndTransformFeedbackEXT(counted.recorder, 0u, 1u, &counter, past);
  CHECK(counted.backend().lost());
  CHECK_EQ(binds.feedback, 0u); }

TEST(vulkan_bind_bounds, a_dynamic_offset_that_moves_a_written_range_past_its_buffer_never_reaches_the_driver)
{ Rig rig;
  const VkDescriptorSetLayout dynamic = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1u);
  const VkPipelineLayout layout = rig.pipeline_of(&dynamic, 1u);
  const VkDescriptorSet set = rig.set_of(dynamic);
  const VkDescriptorBufferInfo info = {as_handle<VkBuffer>(rig.buffer()), 0u, 256u};
  VkWriteDescriptorSet write = {};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = set;
  write.descriptorCount = 1u;
  write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
  write.pBufferInfo = &info;
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 1u, &write, 0u, nullptr);
  CHECK_EQ(binds.updates, 1u);
  const std::uint32_t last = static_cast<std::uint32_t>(av::VulkanWireRig::buffer_bytes - 256u);
  const std::uint32_t past = static_cast<std::uint32_t>(av::VulkanWireRig::buffer_bytes - 255u);
  rig.backend().on_vkCmdBindDescriptorSets(rig.recorder, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0u, 1u, &set, 1u,
                                           &last);
  CHECK_EQ(binds.set_binds, 1u);
  CHECK(!rig.backend().lost());
  rig.backend().on_vkCmdBindDescriptorSets(rig.recorder, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0u, 1u, &set, 1u,
                                           &past);
  CHECK_EQ(binds.set_binds, 1u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("moves a dynamic buffer's range past the end of its buffer")); }
