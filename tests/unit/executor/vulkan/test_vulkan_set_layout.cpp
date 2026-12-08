#include "executor/vulkan/vulkan_set_layout.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::VulkanSetLayout;

namespace {

constexpr std::uint32_t full = 0xFFFFFFFFu;

VkDescriptorSetLayoutBinding binding_of(std::uint32_t binding, VkDescriptorType type, std::uint32_t count,
                                        VkShaderStageFlags stages = VK_SHADER_STAGE_ALL)
{
    VkDescriptorSetLayoutBinding named = {};
    named.binding = binding;
    named.descriptorType = type;
    named.descriptorCount = count;
    named.stageFlags = stages;
    return named;
}

VkDescriptorSetLayoutCreateInfo create_of(const VkDescriptorSetLayoutBinding *bindings, std::uint32_t count,
                                          const void *next = nullptr, VkDescriptorSetLayoutCreateFlags flags = 0u)
{
    VkDescriptorSetLayoutCreateInfo create = {};
    create.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    create.pNext = next;
    create.flags = flags;
    create.bindingCount = count;
    create.pBindings = bindings;
    return create;
}

VkWriteDescriptorSet write_of(std::uint32_t binding, std::uint32_t element, std::uint32_t count, VkDescriptorType type,
                              const void *next = nullptr)
{
    static const VkDescriptorImageInfo   images[8] = {};
    static const VkDescriptorBufferInfo  buffers[8] = {};
    static const VkBufferView            views[8] = {};
    VkWriteDescriptorSet write = {};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.pNext = next;
    write.dstBinding = binding;
    write.dstArrayElement = element;
    write.descriptorCount = count;
    write.descriptorType = type;
    write.pImageInfo = images;
    write.pBufferInfo = buffers;
    write.pTexelBufferView = views;
    return write;
}

VkCopyDescriptorSet copy_of(std::uint32_t from, std::uint32_t from_element, std::uint32_t to, std::uint32_t to_element,
                            std::uint32_t count)
{
    VkCopyDescriptorSet copy = {};
    copy.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
    copy.srcBinding = from;
    copy.srcArrayElement = from_element;
    copy.dstBinding = to;
    copy.dstArrayElement = to_element;
    copy.descriptorCount = count;
    return copy;
}

VkDescriptorUpdateTemplateEntry entry_of(std::uint32_t binding, std::uint32_t element, std::uint32_t count,
                                         VkDescriptorType type, std::size_t stride)
{
    VkDescriptorUpdateTemplateEntry entry = {};
    entry.dstBinding = binding;
    entry.dstArrayElement = element;
    entry.descriptorCount = count;
    entry.descriptorType = type;
    entry.stride = stride;
    return entry;
}

struct Layout {
    explicit Layout(std::uint64_t device = 1u) : platform(), layout(platform, device) {}

    av::Status take(const VkDescriptorSetLayoutBinding *bindings, std::uint32_t count, const void *next = nullptr,
                    VkDescriptorSetLayoutCreateFlags flags = 0u)
    {
        return layout.take(create_of(bindings, count, next, flags));
    }

    av::MockPlatform platform;
    VulkanSetLayout  layout;
};

}

TEST(vulkan_set_layout, bindings_given_out_of_order_are_kept_in_binding_order_and_found_by_number)
{ Layout made;
  const VkDescriptorSetLayoutBinding bindings[3] = {binding_of(9u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1u),
                                                    binding_of(2u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4u),
                                                    binding_of(5u, VK_DESCRIPTOR_TYPE_SAMPLER, 2u)};
  CHECK_STATUS(made.take(bindings, 3u), av::Status::ok);
  CHECK(made.layout.invariants_hold());
  CHECK(made.layout.admits(write_of(2u, 3u, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER), 0u));
  CHECK(made.layout.admits(write_of(9u, 0u, 1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), 0u));
  CHECK(!made.layout.admits(write_of(3u, 0u, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER), 0u));
  CHECK(made.layout.holds(5u));
  CHECK(!made.layout.holds(3u));
  CHECK(made.layout.holds_handles(2u));
  CHECK(!made.layout.varies());
  CHECK_EQ(made.layout.most_variable(), 0u); }

TEST(vulkan_set_layout, a_layout_the_spec_forbids_or_the_executor_does_not_know_is_refused_and_keeps_nothing)
{ const VkDescriptorSetLayoutBinding twice[2] = {binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLER, 1u),
                                                 binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLER, 1u)};
  Layout duplicated;
  CHECK_STATUS(duplicated.take(twice, 2u), av::Status::invalid_parameter);
  CHECK(!duplicated.layout.admits(write_of(1u, 0u, 1u, VK_DESCRIPTOR_TYPE_SAMPLER), 0u));
  CHECK(duplicated.layout.invariants_hold());
  const VkDescriptorSetLayoutBinding unknown[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_NV, 1u)};
  Layout foreign;
  CHECK_STATUS(foreign.take(unknown, 1u), av::Status::not_supported);
  const VkDescriptorSetLayoutBinding dynamic[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1u)};
  Layout pushed;
  CHECK_STATUS(pushed.take(dynamic, 1u, nullptr, VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR),
               av::Status::invalid_parameter);
  Layout nameless;
  CHECK_STATUS(nameless.layout.take(create_of(nullptr, 1u)), av::Status::invalid_parameter); }

TEST(vulkan_set_layout, binding_flags_must_name_every_binding_and_only_the_last_binding_may_vary)
{ const VkDescriptorSetLayoutBinding bindings[2] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 8u),
                                                    binding_of(4u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64u)};
  const VkDescriptorBindingFlags last_varies[2] = {0u, VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT};
  VkDescriptorSetLayoutBindingFlagsCreateInfo flags = {};
  flags.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
  flags.bindingCount = 2u;
  flags.pBindingFlags = last_varies;
  Layout varied;
  CHECK_STATUS(varied.take(bindings, 2u, &flags), av::Status::ok);
  CHECK(varied.layout.varies());
  CHECK_EQ(varied.layout.most_variable(), 64u);
  CHECK(varied.layout.admits(write_of(4u, 9u, 1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), 10u));
  CHECK(!varied.layout.admits(write_of(4u, 10u, 1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), 10u));
  const VkDescriptorBindingFlags first_varies[2] = {VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT, 0u};
  flags.pBindingFlags = first_varies;
  Layout early;
  CHECK_STATUS(early.take(bindings, 2u, &flags), av::Status::invalid_parameter);
  flags.pBindingFlags = last_varies;
  flags.bindingCount = 1u;
  Layout short_flags;
  CHECK_STATUS(short_flags.take(bindings, 2u, &flags), av::Status::invalid_parameter); }

TEST(vulkan_set_layout, a_mutable_binding_needs_its_list_and_holds_only_the_types_listed)
{ const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_MUTABLE_EXT, 4u)};
  const VkDescriptorType held[2] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
  VkMutableDescriptorTypeListEXT list = {2u, held};
  VkMutableDescriptorTypeCreateInfoEXT lists = {};
  lists.sType = VK_STRUCTURE_TYPE_MUTABLE_DESCRIPTOR_TYPE_CREATE_INFO_EXT;
  lists.mutableDescriptorTypeListCount = 1u;
  lists.pMutableDescriptorTypeLists = &list;
  Layout made;
  CHECK_STATUS(made.take(bindings, 1u, &lists), av::Status::ok);
  CHECK(made.layout.admits(write_of(0u, 0u, 2u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), 0u));
  CHECK(made.layout.admits(write_of(0u, 3u, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER), 0u));
  CHECK(!made.layout.admits(write_of(0u, 0u, 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), 0u));
  CHECK(!made.layout.admits(write_of(0u, 0u, 1u, VK_DESCRIPTOR_TYPE_MUTABLE_EXT), 0u));
  Layout listless;
  CHECK_STATUS(listless.take(bindings, 1u), av::Status::invalid_parameter);
  const VkDescriptorType dynamic[1] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC};
  list = {1u, dynamic};
  Layout forbidden;
  CHECK_STATUS(forbidden.take(bindings, 1u, &lists), av::Status::invalid_parameter); }

TEST(vulkan_set_layout, a_write_must_name_a_binding_of_its_type_and_stay_inside_its_array)
{ const VkDescriptorSetLayoutBinding bindings[2] = {binding_of(0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4u),
                                                    binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 0u)};
  Layout made;
  CHECK_STATUS(made.take(bindings, 2u), av::Status::ok);
  CHECK(made.layout.admits(write_of(0u, 0u, 4u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), 0u));
  CHECK(made.layout.admits(write_of(0u, 3u, 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), 0u));
  CHECK(!made.layout.admits(write_of(0u, 3u, 2u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), 0u));
  CHECK(!made.layout.admits(write_of(0u, 0u, full, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), 0u));
  CHECK(!made.layout.admits(write_of(0u, full, 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), 0u));
  CHECK(!made.layout.admits(write_of(0u, 0u, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER), 0u));
  CHECK(!made.layout.admits(write_of(1u, 0u, 1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), 0u));
  CHECK(!made.layout.admits(write_of(7u, 0u, 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), 0u));
  CHECK(!made.layout.admits(write_of(0u, 0u, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), 0u));
  VkWriteDescriptorSet infoless = write_of(0u, 0u, 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  infoless.pBufferInfo = nullptr;
  CHECK(!made.layout.admits(infoless, 0u)); }

TEST(vulkan_set_layout, a_write_rolls_over_into_the_next_alike_bindings_skipping_empty_ones)
{ const VkDescriptorSetLayoutBinding bindings[4] = {binding_of(0u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2u),
                                                    binding_of(1u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 0u),
                                                    binding_of(3u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3u),
                                                    binding_of(4u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8u)};
  Layout made;
  CHECK_STATUS(made.take(bindings, 4u), av::Status::ok);
  CHECK(made.layout.admits(write_of(0u, 1u, 4u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE), 0u));
  CHECK(made.layout.admits(write_of(0u, 4u, 1u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE), 0u));
  CHECK(!made.layout.admits(write_of(0u, 1u, 5u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE), 0u));
  CHECK(!made.layout.admits(write_of(0u, 5u, 1u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE), 0u));
  VulkanSetLayout::Place at{0u, 1u};
  CHECK(made.layout.settle(at, 0u));
  CHECK_EQ(at.binding_, 0u);
  CHECK_EQ(at.element_, 1u);
  CHECK(made.layout.next(at, 0u));
  CHECK_EQ(at.binding_, 3u);
  CHECK_EQ(at.element_, 0u);
  at = VulkanSetLayout::Place{0u, 4u};
  CHECK(made.layout.settle(at, 0u));
  CHECK_EQ(at.binding_, 3u);
  CHECK_EQ(at.element_, 2u);
  at = VulkanSetLayout::Place{4u, 8u};
  CHECK(!made.layout.settle(at, 0u)); }

TEST(vulkan_set_layout, a_write_does_not_roll_over_into_a_binding_of_other_stages_or_with_immutable_samplers)
{ const VkSampler samplers[2] = {};
  VkDescriptorSetLayoutBinding fixed[2] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLER, 2u),
                                           binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLER, 2u)};
  fixed[0].pImmutableSamplers = samplers;
  Layout made;
  CHECK_STATUS(made.take(fixed, 2u), av::Status::ok);
  CHECK(made.layout.fixes(0u));
  CHECK(!made.layout.fixes(1u));
  CHECK(made.layout.admits(write_of(0u, 0u, 2u, VK_DESCRIPTOR_TYPE_SAMPLER), 0u));
  CHECK(!made.layout.admits(write_of(0u, 1u, 2u, VK_DESCRIPTOR_TYPE_SAMPLER), 0u));
  const VkDescriptorSetLayoutBinding staged[2] = {
      binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLER, 2u, VK_SHADER_STAGE_VERTEX_BIT),
      binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLER, 2u, VK_SHADER_STAGE_FRAGMENT_BIT)};
  Layout split;
  CHECK_STATUS(split.take(staged, 2u), av::Status::ok);
  CHECK(!split.layout.admits(write_of(0u, 1u, 2u, VK_DESCRIPTOR_TYPE_SAMPLER), 0u)); }

TEST(vulkan_set_layout, an_inline_block_write_carries_its_bytes_in_four_byte_steps)
{ const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, 64u)};
  Layout made;
  CHECK_STATUS(made.take(bindings, 1u), av::Status::ok);
  CHECK(!made.layout.holds_handles(0u));
  const std::uint8_t bytes[64] = {};
  VkWriteDescriptorSetInlineUniformBlock block = {};
  block.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_INLINE_UNIFORM_BLOCK;
  block.dataSize = 16u;
  block.pData = bytes;
  CHECK(made.layout.admits(write_of(0u, 48u, 16u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, &block), 0u));
  CHECK(!made.layout.admits(write_of(0u, 52u, 16u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, &block), 0u));
  CHECK(!made.layout.admits(write_of(0u, 0u, 16u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK), 0u));
  CHECK(!made.layout.admits(write_of(0u, 0u, 32u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, &block), 0u));
  block.dataSize = 14u;
  CHECK(!made.layout.admits(write_of(0u, 2u, 14u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, &block), 0u));
  block.dataSize = 16u;
  block.pData = nullptr;
  CHECK(!made.layout.admits(write_of(0u, 0u, 16u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, &block), 0u)); }

TEST(vulkan_set_layout, an_acceleration_structure_write_carries_one_structure_per_descriptor)
{ const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 4u)};
  Layout made;
  CHECK_STATUS(made.take(bindings, 1u), av::Status::ok);
  const VkAccelerationStructureKHR structures[4] = {};
  VkWriteDescriptorSetAccelerationStructureKHR named = {};
  named.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
  named.accelerationStructureCount = 3u;
  named.pAccelerationStructures = structures;
  CHECK(made.layout.admits(write_of(0u, 1u, 3u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &named), 0u));
  CHECK(!made.layout.admits(write_of(0u, 0u, 4u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &named), 0u));
  CHECK(!made.layout.admits(write_of(0u, 0u, 3u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR), 0u));
  named.pAccelerationStructures = nullptr;
  CHECK(!made.layout.admits(write_of(0u, 1u, 3u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &named), 0u)); }

TEST(vulkan_set_layout, a_copy_must_fit_both_sets_and_carry_a_type_both_bindings_hold)
{ const VkDescriptorSetLayoutBinding from_bindings[2] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4u),
                                                         binding_of(1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4u)};
  const VkDescriptorSetLayoutBinding to_bindings[2] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2u),
                                                       binding_of(1u, VK_DESCRIPTOR_TYPE_MUTABLE_EXT, 8u)};
  const VkDescriptorType held[1] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE};
  VkMutableDescriptorTypeListEXT lists_of[2] = {{0u, nullptr}, {1u, held}};
  VkMutableDescriptorTypeCreateInfoEXT lists = {};
  lists.sType = VK_STRUCTURE_TYPE_MUTABLE_DESCRIPTOR_TYPE_CREATE_INFO_EXT;
  lists.mutableDescriptorTypeListCount = 2u;
  lists.pMutableDescriptorTypeLists = lists_of;
  Layout from;
  Layout to;
  CHECK_STATUS(from.take(from_bindings, 2u), av::Status::ok);
  CHECK_STATUS(to.take(to_bindings, 2u, &lists), av::Status::ok);
  CHECK(to.layout.admits(copy_of(0u, 2u, 0u, 0u, 2u), 0u, from.layout, 0u));
  CHECK(!to.layout.admits(copy_of(0u, 0u, 0u, 0u, 3u), 0u, from.layout, 0u));
  CHECK(!to.layout.admits(copy_of(0u, 3u, 0u, 0u, 2u), 0u, from.layout, 0u));
  CHECK(!to.layout.admits(copy_of(0u, 0u, 0u, 0u, full), 0u, from.layout, 0u));
  CHECK(to.layout.admits(copy_of(0u, 0u, 1u, 4u, 4u), 0u, from.layout, 0u));
  CHECK(!to.layout.admits(copy_of(1u, 0u, 1u, 0u, 1u), 0u, from.layout, 0u));
  CHECK(from.layout.admits(copy_of(1u, 0u, 0u, 1u, 1u), 0u, to.layout, 0u));
  CHECK(!to.layout.admits(copy_of(1u, 0u, 0u, 0u, 1u), 0u, from.layout, 0u));
  CHECK(!to.layout.admits(copy_of(5u, 0u, 0u, 0u, 1u), 0u, from.layout, 0u)); }

TEST(vulkan_set_layout, an_inline_block_copy_moves_four_byte_steps)
{ const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, 32u)};
  Layout made;
  CHECK_STATUS(made.take(bindings, 1u), av::Status::ok);
  CHECK(made.layout.admits(copy_of(0u, 0u, 0u, 16u, 16u), 0u, made.layout, 0u));
  CHECK(!made.layout.admits(copy_of(0u, 2u, 0u, 16u, 16u), 0u, made.layout, 0u));
  CHECK(!made.layout.admits(copy_of(0u, 0u, 0u, 16u, 6u), 0u, made.layout, 0u)); }

TEST(vulkan_set_layout, a_template_entry_must_fit_the_layout_however_small_its_stride)
{ const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16u)};
  Layout made;
  CHECK_STATUS(made.take(bindings, 1u), av::Status::ok);
  CHECK(made.layout.admits(entry_of(0u, 0u, 16u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0u), 0u));
  CHECK(!made.layout.admits(entry_of(0u, 0u, full, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0u), 0u));
  CHECK(!made.layout.admits(entry_of(0u, 0u, 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 0u), 0u));
  CHECK(!made.layout.admits(entry_of(0u, 0u, 1u, VK_DESCRIPTOR_TYPE_MUTABLE_EXT, 0u), 0u));
  CHECK(!made.layout.admits(entry_of(2u, 0u, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0u), 0u));
  const VkDescriptorSetLayoutBinding block[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, 16u)};
  Layout inlined;
  CHECK_STATUS(inlined.take(block, 1u), av::Status::ok);
  CHECK(inlined.layout.admits(entry_of(0u, 4u, 12u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, 0u), 0u));
  CHECK(!inlined.layout.admits(entry_of(0u, 4u, 10u, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, 0u), 0u)); }

TEST(vulkan_set_layout, layouts_defined_alike_match_and_any_difference_does_not)
{ const VkDescriptorSetLayoutBinding bindings[2] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4u),
                                                    binding_of(1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4u)};
  const VkDescriptorSetLayoutBinding reordered[2] = {bindings[1], bindings[0]};
  const VkDescriptorSetLayoutBinding larger[2] = {bindings[0], binding_of(1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 5u)};
  Layout first;
  Layout second;
  Layout grown;
  Layout pushed;
  CHECK_STATUS(first.take(bindings, 2u), av::Status::ok);
  CHECK_STATUS(second.take(reordered, 2u), av::Status::ok);
  CHECK_STATUS(grown.take(larger, 2u), av::Status::ok);
  CHECK_STATUS(pushed.take(bindings, 2u, nullptr, VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR), av::Status::ok);
  CHECK(first.layout.matches(first.layout));
  CHECK(first.layout.matches(second.layout));
  CHECK(!first.layout.matches(grown.layout));
  CHECK(!first.layout.matches(pushed.layout));
  CHECK(pushed.layout.pushed()); }

TEST(vulkan_set_layout, a_set_s_descriptor_buffer_footprint_is_known_once_measured_and_its_variable_binding_is_its_last)
{ const VkDescriptorSetLayoutBinding bindings[2] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 8u),
                                                    binding_of(4u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64u)};
  const VkDescriptorBindingFlags last_varies[2] = {0u, VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT};
  VkDescriptorSetLayoutBindingFlagsCreateInfo flags = {};
  flags.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
  flags.bindingCount = 2u;
  flags.pBindingFlags = last_varies;
  Layout varied;
  CHECK_STATUS(varied.take(bindings, 2u, &flags), av::Status::ok);
  std::uint32_t binding = 0u;
  CHECK(varied.layout.variable_binding(binding));
  CHECK_EQ(binding, 4u);
  std::uint64_t bytes = 1u;
  CHECK(!varied.layout.footprint(bytes));
  CHECK_EQ(bytes, 0u);
  varied.layout.occupy(256u);
  CHECK(varied.layout.footprint(bytes));
  CHECK_EQ(bytes, 256u);
  Layout fixed;
  CHECK_STATUS(fixed.take(bindings, 2u), av::Status::ok);
  binding = 9u;
  CHECK(!fixed.layout.variable_binding(binding));
  CHECK_EQ(binding, 9u);
  fixed.layout.occupy(0u);
  CHECK(fixed.layout.footprint(bytes));
  CHECK_EQ(bytes, 0u); }

TEST(vulkan_set_layout, users_are_counted_until_the_last_lets_go)
{ Layout made(7u);
  CHECK_EQ(made.layout.device(), 7u);
  made.layout.retain();
  made.layout.retain();
  CHECK(!made.layout.release());
  CHECK_EQ(made.layout.users(), 1u);
  CHECK(made.layout.release());
  CHECK(made.layout.release());
  CHECK_EQ(made.layout.users(), 0u); }
