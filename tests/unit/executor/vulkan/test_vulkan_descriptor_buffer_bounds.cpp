#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_backend_probe.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

using HandleKind = av::vkproto::HandleKind;

namespace {

struct BindDriver {
    std::uint64_t next = 0x40000u;
    std::uint32_t buffer_binds = 0u;
    std::uint32_t offsets = 0u;
    std::uint32_t samplers = 0u;
};

BindDriver binds;

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
constexpr VkDeviceSize layout_bytes = 128u;
constexpr VkDeviceSize variable_offset = 32u;
constexpr std::uint64_t buffer_bytes = 4096u;
constexpr std::uint64_t first_address = 0x100000u;
constexpr VkDescriptorSetLayoutCreateFlags in_buffers = VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT;
constexpr VkBufferUsageFlags resources = VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT;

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
        if (link->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_PROPERTIES_EXT) continue;
        auto *const buffers = reinterpret_cast<VkPhysicalDeviceDescriptorBufferPropertiesEXT *>(link);
        buffers->maxDescriptorBufferBindings = 3u;
        buffers->descriptorBufferOffsetAlignment = 64u;
        buffers->maxSamplerDescriptorBufferRange = 4096u;
        buffers->maxResourceDescriptorBufferRange = 1u << 20u;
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

static VKAPI_ATTR void VKAPI_CALL fake_buffers(VkCommandBuffer, uint32_t, const VkDescriptorBufferBindingInfoEXT *)
{
    binds.buffer_binds++;
}

static VKAPI_ATTR void VKAPI_CALL fake_offsets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t,
                                               const uint32_t *, const VkDeviceSize *)
{
    binds.offsets++;
}

static VKAPI_ATTR void VKAPI_CALL fake_offsets2(VkCommandBuffer, const VkSetDescriptorBufferOffsetsInfoEXT *)
{
    binds.offsets++;
}

static VKAPI_ATTR void VKAPI_CALL fake_samplers(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t)
{
    binds.samplers++;
}

static VKAPI_ATTR void VKAPI_CALL fake_samplers2(VkCommandBuffer, const VkBindDescriptorBufferEmbeddedSamplersInfoEXT *)
{
    binds.samplers++;
}

static VKAPI_ATTR void VKAPI_CALL fake_layout_size(VkDevice, VkDescriptorSetLayout, VkDeviceSize *bytes)
{
    *bytes = layout_bytes;
}

static VKAPI_ATTR void VKAPI_CALL fake_binding_offset(VkDevice, VkDescriptorSetLayout, uint32_t, VkDeviceSize *offset)
{
    *offset = variable_offset;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{
    struct Entry {
        const char        *name;
        PFN_vkVoidFunction function;
    };
    const Entry entries[] = {
        {"vkCmdBindDescriptorBuffersEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_buffers)},
        {"vkCmdSetDescriptorBufferOffsetsEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_offsets)},
        {"vkCmdSetDescriptorBufferOffsets2EXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_offsets2)},
        {"vkCmdBindDescriptorBufferEmbeddedSamplersEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_samplers)},
        {"vkCmdBindDescriptorBufferEmbeddedSamplers2EXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_samplers2)},
        {"vkGetDescriptorSetLayoutSizeEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_layout_size)},
        {"vkGetDescriptorSetLayoutBindingOffsetEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_binding_offset)},
    };
    for (const Entry &entry : entries)
        if (std::strcmp(name, entry.name) == 0) return entry.function;
    return nullptr;
}

}

namespace {

struct Rig : av::VulkanWireRig {
    Rig() : probe(backend())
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

    VkDescriptorSetLayout layout_of(VkDescriptorType type, std::uint32_t count,
                                    VkDescriptorSetLayoutCreateFlags flags = in_buffers, const void *next = nullptr)
    {
        VkDescriptorSetLayoutBinding named = {};
        named.descriptorType = type;
        named.descriptorCount = count;
        named.stageFlags = VK_SHADER_STAGE_ALL;
        VkDescriptorSetLayoutCreateInfo create = {};
        create.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        create.pNext = next;
        create.flags = flags;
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

    // Binds count descriptor buffers of buffer_bytes each, the first at first_address and each next one 1 MiB on.
    void bind_buffers(VkCommandBuffer on, std::uint32_t count, VkBufferUsageFlags usage = resources,
                      std::uint64_t bytes = buffer_bytes)
    {
        VkDescriptorBufferBindingInfoEXT infos[3] = {};
        for (std::uint32_t at = 0u; at < count; at++) {
            const std::uint64_t made = buffer();
            const std::uint64_t address = first_address + at * 0x100000u;
            CHECK(probe.addresses().note_buffer(device, made, bytes));
            CHECK(probe.addresses().note_address(device, made, address));
            infos[at].sType = VK_STRUCTURE_TYPE_DESCRIPTOR_BUFFER_BINDING_INFO_EXT;
            infos[at].address = address;
            infos[at].usage = usage;
        }
        backend().on_vkCmdBindDescriptorBuffersEXT(on, count, infos);
    }

    av::VulkanBackendProbe probe;
    VkCommandBuffer        recorder = VK_NULL_HANDLE;
    std::uint64_t          descriptors = 0u;
};

}

namespace {

void offsets(Rig &rig, VkPipelineLayout layout, std::uint32_t first, std::uint32_t count, const std::uint32_t *indices)
{ const VkDeviceSize at[4] = {};
  rig.backend().on_vkCmdSetDescriptorBufferOffsetsEXT(rig.recorder, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, first, count,
                                                      indices, at); }

void offset(Rig &rig, VkPipelineLayout layout, std::uint32_t index, VkDeviceSize at)
{ rig.backend().on_vkCmdSetDescriptorBufferOffsetsEXT(rig.recorder, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0u, 1u,
                                                      &index, &at); }

}

TEST(vulkan_descriptor_buffer_bounds, more_descriptor_buffers_than_the_device_binds_never_reach_the_driver)
{ Rig rig;
  rig.backend().on_vkCmdBindDescriptorBuffersEXT(rig.recorder, 0u, nullptr);
  CHECK_EQ(binds.buffer_binds, 1u);
  VkDescriptorBufferBindingInfoEXT infos[200] = {};
  rig.backend().on_vkCmdBindDescriptorBuffersEXT(rig.recorder, 200u, infos);
  CHECK_EQ(binds.buffer_binds, 1u);
  CHECK(rig.backend().lost());
  Rig one_past;
  one_past.backend().on_vkCmdBindDescriptorBuffersEXT(one_past.recorder, 4u, infos);
  CHECK_EQ(binds.buffer_binds, 0u);
  CHECK(one_past.backend().lost()); }

TEST(vulkan_descriptor_buffer_bounds, offsets_for_sets_of_the_layout_from_bound_buffers_reach_the_driver)
{ Rig rig;
  rig.bind_buffers(rig.recorder, 3u);
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkDescriptorSetLayout layouts[2] = {plain, plain};
  const VkPipelineLayout layout = rig.pipeline_of(layouts, 2u);
  const std::uint32_t indices[2] = {0u, 2u};
  offsets(rig, layout, 0u, 2u, indices);
  offsets(rig, layout, 1u, 1u, indices + 1);
  VkPipelineLayoutCreateInfo chained = {};
  chained.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  chained.setLayoutCount = 2u;
  chained.pSetLayouts = layouts;
  const VkDeviceSize at[2] = {};
  VkSetDescriptorBufferOffsetsInfoEXT info = {};
  info.sType = VK_STRUCTURE_TYPE_SET_DESCRIPTOR_BUFFER_OFFSETS_INFO_EXT;
  info.pNext = &chained;
  info.stageFlags = VK_SHADER_STAGE_ALL;
  info.setCount = 2u;
  info.pBufferIndices = indices;
  info.pOffsets = at;
  rig.backend().on_vkCmdSetDescriptorBufferOffsets2EXT(rig.recorder, &info);
  CHECK_EQ(binds.offsets, 3u);
  CHECK(!rig.backend().lost());
  info.firstSet = 1u;
  rig.backend().on_vkCmdSetDescriptorBufferOffsets2EXT(rig.recorder, &info);
  CHECK_EQ(binds.offsets, 3u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_descriptor_buffer_bounds, an_index_the_device_has_but_this_command_buffer_has_not_bound_never_reaches_the_driver)
{ Rig rig;
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkPipelineLayout layout = rig.pipeline_of(&plain, 1u);
  const VkCommandBuffer other = as_handle<VkCommandBuffer>(rig.command_buffer(rig.pool(0u)));
  rig.bind_buffers(other, 3u);
  rig.bind_buffers(rig.recorder, 1u);
  offset(rig, layout, 0u, 0u);
  CHECK_EQ(binds.offsets, 1u);
  offset(rig, layout, 1u, 0u);
  CHECK_EQ(binds.offsets, 1u);
  CHECK(rig.backend().lost());
  Rig begun;
  const VkDescriptorSetLayout again = begun.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  begun.bind_buffers(begun.recorder, 1u);
  VkCommandBufferBeginInfo begin = {};
  begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  CHECK_EQ(static_cast<int>(begun.backend().on_vkBeginCommandBuffer(begun.recorder, &begin)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(begun.probe.bound_buffers().count(), 0u);
  offset(begun, begun.pipeline_of(&again, 1u), 0u, 0u);
  CHECK_EQ(binds.offsets, 0u);
  CHECK(begun.backend().lost()); }

TEST(vulkan_descriptor_buffer_bounds, a_set_must_lie_aligned_inside_the_buffer_bound_at_its_index)
{ Rig rig;
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const VkPipelineLayout layout = rig.pipeline_of(&plain, 1u);
  rig.bind_buffers(rig.recorder, 2u);
  offset(rig, layout, 1u, buffer_bytes - layout_bytes);
  CHECK_EQ(binds.offsets, 1u);
  CHECK(!rig.backend().lost());
  offset(rig, layout, 1u, buffer_bytes - layout_bytes + 64u);
  CHECK_EQ(binds.offsets, 1u);
  CHECK(rig.backend().lost());
  Rig misaligned;
  const VkDescriptorSetLayout one = misaligned.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  misaligned.bind_buffers(misaligned.recorder, 1u);
  offset(misaligned, misaligned.pipeline_of(&one, 1u), 0u, 32u);
  CHECK(misaligned.backend().lost());
  Rig wrapping;
  const VkDescriptorSetLayout two = wrapping.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  wrapping.bind_buffers(wrapping.recorder, 1u);
  offset(wrapping, wrapping.pipeline_of(&two, 1u), 0u, ~VkDeviceSize{63});
  CHECK(wrapping.backend().lost());
  CHECK_EQ(binds.offsets, 0u); }

TEST(vulkan_descriptor_buffer_bounds, a_variable_count_binding_is_not_counted_against_the_buffer)
{ Rig rig;
  const VkDescriptorBindingFlags varies[1] = {VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT};
  VkDescriptorSetLayoutBindingFlagsCreateInfo flags = {};
  flags.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
  flags.bindingCount = 1u;
  flags.pBindingFlags = varies;
  const VkDescriptorSetLayout bindless = rig.layout_of(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000u, in_buffers, &flags);
  const VkPipelineLayout layout = rig.pipeline_of(&bindless, 1u);
  rig.bind_buffers(rig.recorder, 1u);
  offset(rig, layout, 0u, buffer_bytes - 64u);
  CHECK_EQ(binds.offsets, 1u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_descriptor_buffer_bounds, a_set_of_a_layout_made_without_descriptor_buffers_is_refused)
{ Rig rig;
  const VkDescriptorSetLayout pooled = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u, 0u);
  rig.bind_buffers(rig.recorder, 1u);
  offset(rig, rig.pipeline_of(&pooled, 1u), 0u, 0u);
  CHECK_EQ(binds.offsets, 0u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_descriptor_buffer_bounds, a_set_in_a_sampler_buffer_stays_within_the_device_s_sampler_range)
{ Rig rig;
  const VkDescriptorSetLayout sampled = rig.layout_of(VK_DESCRIPTOR_TYPE_SAMPLER, 1u);
  const VkPipelineLayout layout = rig.pipeline_of(&sampled, 1u);
  rig.bind_buffers(rig.recorder, 1u, VK_BUFFER_USAGE_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT, 1u << 20u);
  offset(rig, layout, 0u, 4096u - layout_bytes);
  CHECK_EQ(binds.offsets, 1u);
  offset(rig, layout, 0u, 4096u);
  CHECK_EQ(binds.offsets, 1u);
  CHECK(rig.backend().lost()); }

TEST(vulkan_descriptor_buffer_bounds, a_destroyed_pool_or_device_forgets_what_its_command_buffers_bound)
{ Rig rig;
  const std::uint64_t pool = rig.pool(0u);
  rig.bind_buffers(as_handle<VkCommandBuffer>(rig.command_buffer(pool)), 1u);
  rig.bind_buffers(rig.recorder, 1u);
  CHECK_EQ(rig.probe.bound_buffers().count(), 2u);
  rig.backend().on_vkDestroyCommandPool(rig.host(), as_handle<VkCommandPool>(pool), nullptr);
  CHECK_EQ(rig.probe.bound_buffers().count(), 1u);
  CHECK(rig.destroy_device());
  CHECK_EQ(rig.probe.bound_buffers().count(), 0u); }

TEST(vulkan_descriptor_buffer_bounds, offsets_past_the_layout_sets_or_from_a_buffer_index_past_the_bindings_never_reach_the_driver)
{ Rig rig;
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const std::uint32_t distant[1] = {0x7fffffffu};
  offsets(rig, rig.pipeline_of(&plain, 1u), 0u, 1u, distant);
  CHECK(rig.backend().lost());
  Rig one_past;
  const VkDescriptorSetLayout again = one_past.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const std::uint32_t third[1] = {3u};
  offsets(one_past, one_past.pipeline_of(&again, 1u), 0u, 1u, third);
  CHECK(one_past.backend().lost());
  Rig past_sets;
  const VkDescriptorSetLayout one = past_sets.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  const std::uint32_t first[2] = {0u, 0u};
  offsets(past_sets, past_sets.pipeline_of(&one, 1u), 0x7fffffffu, 1u, first);
  CHECK(past_sets.backend().lost());
  Rig two_sets;
  const VkDescriptorSetLayout only = two_sets.layout_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u);
  offsets(two_sets, two_sets.pipeline_of(&only, 1u), 0u, 2u, first);
  CHECK(two_sets.backend().lost());
  CHECK_EQ(binds.offsets, 0u); }

TEST(vulkan_descriptor_buffer_bounds, embedded_samplers_bind_only_to_a_set_the_layout_has)
{ Rig rig;
  const VkDescriptorSetLayout plain = rig.layout_of(VK_DESCRIPTOR_TYPE_SAMPLER, 1u);
  const VkDescriptorSetLayout layouts[2] = {plain, VK_NULL_HANDLE};
  const VkPipelineLayout layout = rig.pipeline_of(layouts, 2u);
  rig.backend().on_vkCmdBindDescriptorBufferEmbeddedSamplersEXT(rig.recorder, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0u);
  VkPipelineLayoutCreateInfo chained = {};
  chained.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  chained.setLayoutCount = 1u;
  chained.pSetLayouts = layouts;
  VkBindDescriptorBufferEmbeddedSamplersInfoEXT info = {};
  info.sType = VK_STRUCTURE_TYPE_BIND_DESCRIPTOR_BUFFER_EMBEDDED_SAMPLERS_INFO_EXT;
  info.pNext = &chained;
  info.stageFlags = VK_SHADER_STAGE_ALL;
  rig.backend().on_vkCmdBindDescriptorBufferEmbeddedSamplers2EXT(rig.recorder, &info);
  CHECK_EQ(binds.samplers, 2u);
  CHECK(!rig.backend().lost());
  info.set = 1u;
  rig.backend().on_vkCmdBindDescriptorBufferEmbeddedSamplers2EXT(rig.recorder, &info);
  CHECK(rig.backend().lost());
  Rig gap;
  const VkDescriptorSetLayout sampled = gap.layout_of(VK_DESCRIPTOR_TYPE_SAMPLER, 1u);
  const VkDescriptorSetLayout holes[2] = {sampled, VK_NULL_HANDLE};
  gap.backend().on_vkCmdBindDescriptorBufferEmbeddedSamplersEXT(gap.recorder, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                                               gap.pipeline_of(holes, 2u), 1u);
  CHECK(gap.backend().lost());
  Rig distant;
  const VkDescriptorSetLayout lone = distant.layout_of(VK_DESCRIPTOR_TYPE_SAMPLER, 1u);
  distant.backend().on_vkCmdBindDescriptorBufferEmbeddedSamplersEXT(distant.recorder, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                                                   distant.pipeline_of(&lone, 1u), 0x40000000u);
  CHECK(distant.backend().lost());
  CHECK_EQ(binds.samplers, 0u); }

// The session ends every object a guest left alive; this driver made none of them real.
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool, const VkAllocationCallbacks *) {}
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice, VkBuffer, const VkAllocationCallbacks *) {}
