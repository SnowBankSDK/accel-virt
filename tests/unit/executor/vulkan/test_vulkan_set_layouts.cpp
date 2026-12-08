#include "executor/vulkan/vulkan_set_layouts.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::VulkanSetLayout;
using av::VulkanSetLayouts;

namespace {

VkDescriptorSetLayoutBinding binding_of(std::uint32_t binding, VkDescriptorType type, std::uint32_t count = 1u)
{
    VkDescriptorSetLayoutBinding named = {};
    named.binding = binding;
    named.descriptorType = type;
    named.descriptorCount = count;
    named.stageFlags = VK_SHADER_STAGE_ALL;
    return named;
}

VkDescriptorSetLayoutCreateInfo create_of(const VkDescriptorSetLayoutBinding *bindings, std::uint32_t count,
                                          const void *next = nullptr)
{
    VkDescriptorSetLayoutCreateInfo create = {};
    create.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    create.pNext = next;
    create.bindingCount = count;
    create.pBindings = bindings;
    return create;
}

av::Status make(VulkanSetLayouts &layouts, std::uint64_t made, std::uint64_t device,
                const VkDescriptorSetLayoutCreateInfo &create)
{
    VulkanSetLayout *layout = nullptr;
    const av::Status prepared = layouts.prepare(device, create, layout);
    if (prepared != av::Status::ok) return prepared;
    return layouts.take_layout(made, layout);
}

VkDescriptorSetLayout layout_handle(std::uint64_t number)
{
    return reinterpret_cast<VkDescriptorSetLayout>(number);
}

}

TEST(vulkan_set_layouts, a_layout_its_sets_its_templates_and_its_pipelines_all_find_the_same_record)
{ av::MockPlatform platform;
  VulkanSetLayouts layouts(platform);
  const VkDescriptorSetLayoutBinding bindings[2] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4u),
                                                    binding_of(3u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)};
  CHECK_STATUS(make(layouts, 10u, 1u, create_of(bindings, 2u)), av::Status::ok);
  const VulkanSetLayout *const layout = layouts.layout(10u);
  CHECK(layout != nullptr);
  CHECK_EQ(layout->device(), 1u);
  CHECK_STATUS(layouts.make_room(2u), av::Status::ok);
  CHECK_STATUS(layouts.take_set(30u, *layout, 0u), av::Status::ok);
  CHECK_STATUS(layouts.take_template(40u, *layout), av::Status::ok);
  const VkDescriptorSetLayout sets[2] = {layout_handle(10u), layout_handle(11u)};
  CHECK_STATUS(layouts.take_pipeline(20u, 1u, sets, 2u), av::Status::ok);
  std::uint32_t variable = 9u;
  CHECK(layouts.of_set(30u, variable) == layout);
  CHECK_EQ(variable, 0u);
  CHECK(layouts.of_template(40u) == layout);
  CHECK(layouts.of_pipeline(20u, 0u) == layout);
  CHECK(layouts.of_pipeline(20u, 1u) == nullptr);
  CHECK(layouts.of_pipeline(20u, 2u) == nullptr);
  CHECK(layouts.of_pipeline(21u, 0u) == nullptr);
  CHECK_EQ(layouts.count(), 4u);
  CHECK_EQ(layouts.layouts(), 1u);
  CHECK(layouts.invariants_hold()); }

TEST(vulkan_set_layouts, a_handle_is_found_only_in_the_role_it_was_kept_for)
{ av::MockPlatform platform;
  VulkanSetLayouts layouts(platform);
  const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLER)};
  CHECK_STATUS(make(layouts, 10u, 1u, create_of(bindings, 1u)), av::Status::ok);
  CHECK_STATUS(layouts.take_set(30u, *layouts.layout(10u), 0u), av::Status::ok);
  std::uint32_t variable = 0u;
  CHECK(layouts.of_set(10u, variable) == nullptr);
  CHECK(layouts.layout(30u) == nullptr);
  CHECK(layouts.of_template(30u) == nullptr);
  CHECK(layouts.layout(0u) == nullptr); }

TEST(vulkan_set_layouts, a_set_keeps_its_variable_count_and_its_layout_after_the_layout_handle_is_destroyed)
{ av::MockPlatform platform;
  VulkanSetLayouts layouts(platform);
  const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 100u)};
  const VkDescriptorBindingFlags varies[1] = {VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT};
  VkDescriptorSetLayoutBindingFlagsCreateInfo flags = {};
  flags.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
  flags.bindingCount = 1u;
  flags.pBindingFlags = varies;
  CHECK_STATUS(make(layouts, 10u, 1u, create_of(bindings, 1u, &flags)), av::Status::ok);
  CHECK_STATUS(layouts.take_set(30u, *layouts.layout(10u), 7u), av::Status::ok);
  const VkDescriptorSetLayout sets[1] = {layout_handle(10u)};
  CHECK_STATUS(layouts.take_pipeline(20u, 1u, sets, 1u), av::Status::ok);
  layouts.forget(10u);
  CHECK(layouts.layout(10u) == nullptr);
  std::uint32_t variable = 0u;
  const VulkanSetLayout *const kept = layouts.of_set(30u, variable);
  CHECK(kept != nullptr);
  CHECK_EQ(variable, 7u);
  CHECK(kept->varies());
  CHECK(layouts.of_pipeline(20u, 0u) == kept);
  layouts.forget(30u);
  CHECK_EQ(layouts.layouts(), 1u);
  layouts.forget(20u);
  CHECK_EQ(layouts.layouts(), 0u);
  CHECK_EQ(layouts.count(), 0u);
  CHECK(layouts.invariants_hold()); }

TEST(vulkan_set_layouts, a_handle_kept_again_lets_its_old_layout_go)
{ av::MockPlatform platform;
  VulkanSetLayouts layouts(platform);
  const VkDescriptorSetLayoutBinding first[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLER)};
  const VkDescriptorSetLayoutBinding second[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)};
  CHECK_STATUS(make(layouts, 10u, 1u, create_of(first, 1u)), av::Status::ok);
  CHECK_STATUS(make(layouts, 10u, 1u, create_of(second, 1u)), av::Status::ok);
  CHECK_EQ(layouts.layouts(), 1u);
  CHECK_STATUS(layouts.take_set(30u, *layouts.layout(10u), 0u), av::Status::ok);
  CHECK_STATUS(layouts.take_set(30u, *layouts.layout(10u), 0u), av::Status::ok);
  CHECK_EQ(layouts.count(), 2u);
  CHECK(layouts.invariants_hold()); }

TEST(vulkan_set_layouts, layouts_are_forgotten_by_their_device_and_by_clearing)
{ av::MockPlatform platform;
  VulkanSetLayouts layouts(platform);
  const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLER)};
  CHECK_STATUS(make(layouts, 10u, 1u, create_of(bindings, 1u)), av::Status::ok);
  CHECK_STATUS(make(layouts, 11u, 2u, create_of(bindings, 1u)), av::Status::ok);
  CHECK_STATUS(layouts.take_set(31u, *layouts.layout(11u), 0u), av::Status::ok);
  const VkDescriptorSetLayout sets[1] = {layout_handle(11u)};
  CHECK_STATUS(layouts.take_pipeline(21u, 2u, sets, 1u), av::Status::ok);
  layouts.forget_device(2u);
  CHECK_EQ(layouts.count(), 1u);
  CHECK_EQ(layouts.layouts(), 1u);
  CHECK(layouts.layout(10u) != nullptr);
  layouts.clear();
  CHECK_EQ(layouts.count(), 0u);
  CHECK_EQ(layouts.layouts(), 0u);
  CHECK(layouts.invariants_hold()); }

TEST(vulkan_set_layouts, a_layout_refused_or_given_no_handle_keeps_nothing)
{ av::MockPlatform platform;
  VulkanSetLayouts layouts(platform);
  const VkDescriptorSetLayoutBinding twice[2] = {binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLER),
                                                 binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLER)};
  VulkanSetLayout *layout = nullptr;
  CHECK_STATUS(layouts.prepare(1u, create_of(twice, 2u), layout), av::Status::invalid_parameter);
  CHECK(layout == nullptr);
  CHECK_EQ(layouts.layouts(), 0u);
  CHECK_STATUS(make(layouts, 0u, 1u, create_of(twice, 1u)), av::Status::invalid_parameter);
  CHECK_EQ(layouts.layouts(), 0u);
  CHECK_STATUS(layouts.take_layout(10u, nullptr), av::Status::invalid_parameter);
  CHECK_STATUS(layouts.take_pipeline(14u, 1u, nullptr, 2u), av::Status::invalid_parameter);
  CHECK_STATUS(layouts.prepare(1u, create_of(twice, 1u), layout), av::Status::ok);
  layouts.discard(layout);
  CHECK_EQ(layouts.layouts(), 0u);
  CHECK_STATUS(layouts.make_room(0xFFFFFFFFu), av::Status::no_memory);
  CHECK(layouts.invariants_hold()); }

TEST(vulkan_set_layouts, a_layout_the_host_cannot_find_room_for_is_kept_nowhere)
{ const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(3u, VK_DESCRIPTOR_TYPE_SAMPLER)};
  std::uint32_t refused = 0u;
  for (std::uint32_t at = 1u; at < 6u; at++) {
      av::MockPlatform platform;
      VulkanSetLayouts layouts(platform);
      platform.fail_allocation_at(at);
      if (make(layouts, 16u, 1u, create_of(bindings, 1u)) == av::Status::ok) continue;
      refused++;
      CHECK_EQ(layouts.count(), 0u);
      CHECK_EQ(layouts.layouts(), 0u);
      CHECK(layouts.invariants_hold());
  }
  CHECK(refused != 0u);
  for (std::uint32_t at = 1u; at < 6u; at++) {
      av::MockPlatform platform;
      VulkanSetLayouts layouts(platform);
      CHECK_STATUS(make(layouts, 10u, 1u, create_of(bindings, 1u)), av::Status::ok);
      const VkDescriptorSetLayout sets[1] = {layout_handle(10u)};
      platform.fail_allocation_at(at);
      if (layouts.take_pipeline(16u, 1u, sets, 1u) == av::Status::ok) continue;
      CHECK_EQ(layouts.count(), 1u);
      CHECK_EQ(layouts.layout(10u)->users(), 1u);
      CHECK(layouts.invariants_hold());
  } }

TEST(vulkan_set_layouts, a_pipeline_binds_only_sets_of_its_own_layouts_inside_its_set_count_with_one_offset_per_dynamic_buffer)
{ av::MockPlatform platform;
  VulkanSetLayouts layouts(platform);
  const VkDescriptorSetLayoutBinding dynamic[2] = {binding_of(0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2u),
                                                   binding_of(1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC)};
  const VkDescriptorSetLayoutBinding sampled[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)};
  CHECK_STATUS(make(layouts, 10u, 1u, create_of(dynamic, 2u)), av::Status::ok);
  CHECK_STATUS(make(layouts, 11u, 1u, create_of(sampled, 1u)), av::Status::ok);
  CHECK_STATUS(layouts.make_room(3u), av::Status::ok);
  CHECK_STATUS(layouts.take_set(30u, *layouts.layout(10u), 0u), av::Status::ok);
  CHECK_STATUS(layouts.take_set(31u, *layouts.layout(11u), 0u), av::Status::ok);
  const VkDescriptorSetLayout set_layouts[2] = {layout_handle(10u), layout_handle(11u)};
  CHECK_STATUS(layouts.take_pipeline(20u, 1u, set_layouts, 2u), av::Status::ok);
  CHECK_EQ(layouts.sets_of(20u), 2u);
  CHECK_EQ(layouts.sets_of(21u), 0u);
  const VkDescriptorSet both[2] = {reinterpret_cast<VkDescriptorSet>(std::uintptr_t{30u}),
                                   reinterpret_cast<VkDescriptorSet>(std::uintptr_t{31u})};
  const VkDescriptorSet swapped[2] = {both[1], both[0]};
  const VkDescriptorSet unknown[1] = {reinterpret_cast<VkDescriptorSet>(std::uintptr_t{99u})};
  const VkDescriptorSet none[1] = {VK_NULL_HANDLE};
  CHECK(layouts.binds(20u, 0u, both, 2u, 3u));
  CHECK(!layouts.binds(20u, 0u, both, 2u, 2u));
  CHECK(!layouts.binds(20u, 0u, both, 2u, 4u));
  CHECK(!layouts.binds(20u, 0u, swapped, 2u, 3u));
  CHECK(layouts.binds(20u, 1u, both + 1, 1u, 0u));
  CHECK(!layouts.binds(20u, 2u, both + 1, 1u, 0u));
  CHECK(!layouts.binds(20u, 0x01000000u, both, 1u, 3u));
  CHECK(!layouts.binds(20u, 0u, unknown, 1u, 0u));
  CHECK(layouts.binds(20u, 0u, none, 1u, 0u));
  CHECK(!layouts.binds(21u, 0u, both, 1u, 3u));
  CHECK(!layouts.binds(20u, 0u, nullptr, 1u, 0u));
  VkPipelineLayoutCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  create.setLayoutCount = 2u;
  create.pSetLayouts = set_layouts;
  CHECK(layouts.binds(create, 0u, both, 2u, 3u));
  CHECK(!layouts.binds(create, 0u, swapped, 2u, 3u));
  CHECK(!layouts.binds(create, 1u, both, 2u, 0u));
  std::uint64_t uniforms = 9u;
  std::uint64_t storage = 9u;
  CHECK(layouts.dynamic_totals(create, uniforms, storage));
  CHECK_EQ(uniforms, 2u);
  CHECK_EQ(storage, 1u);
  const VkDescriptorSetLayout forged[1] = {layout_handle(77u)};
  create.setLayoutCount = 1u;
  create.pSetLayouts = forged;
  CHECK(!layouts.dynamic_totals(create, uniforms, storage));
  create.pSetLayouts = nullptr;
  CHECK(!layouts.dynamic_totals(create, uniforms, storage));
  CHECK(layouts.invariants_hold()); }

TEST(vulkan_set_layouts, dynamic_descriptors_take_slots_in_binding_then_element_order)
{ av::MockPlatform platform;
  VulkanSetLayouts layouts(platform);
  const VkDescriptorSetLayoutBinding bindings[4] = {binding_of(5u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 2u),
                                                    binding_of(0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3u),
                                                    binding_of(2u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4u),
                                                    binding_of(7u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)};
  CHECK_STATUS(make(layouts, 10u, 1u, create_of(bindings, 4u)), av::Status::ok);
  const VulkanSetLayout *const layout = layouts.layout(10u);
  CHECK_EQ(layout->dynamics(), 5u);
  std::uint32_t slot = 99u;
  CHECK(layout->dynamic_slot(VulkanSetLayout::Place{0u, 2u}, slot));
  CHECK_EQ(slot, 2u);
  CHECK(layout->dynamic_slot(VulkanSetLayout::Place{5u, 1u}, slot));
  CHECK_EQ(slot, 4u);
  CHECK(!layout->dynamic_slot(VulkanSetLayout::Place{5u, 2u}, slot));
  CHECK(!layout->dynamic_slot(VulkanSetLayout::Place{2u, 0u}, slot));
  CHECK(!layout->dynamic_slot(VulkanSetLayout::Place{7u, 0u}, slot));
  CHECK(!layout->dynamic_slot(VulkanSetLayout::Place{9u, 0u}, slot)); }
