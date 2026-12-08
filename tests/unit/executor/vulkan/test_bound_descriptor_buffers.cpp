#include "executor/shim/host_heap.hpp"
#include "executor/vulkan/bound_descriptor_buffers.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::BoundDescriptorBuffers;

namespace {

constexpr VkBufferUsageFlags resources = VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT;
constexpr VkBufferUsageFlags samplers = VK_BUFFER_USAGE_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT;

VkDescriptorBufferBindingInfoEXT binding_of(std::uint64_t address, VkBufferUsageFlags usage, const void *next = nullptr)
{ VkDescriptorBufferBindingInfoEXT info = {};
  info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_BUFFER_BINDING_INFO_EXT;
  info.pNext = next;
  info.address = address;
  info.usage = usage;
  return info; }

}

TEST(bound_descriptor_buffers, a_command_buffer_s_bindings_answer_by_index_and_only_up_to_what_it_bound)
{ av::HostHeap heap;
  BoundDescriptorBuffers bound(heap);
  const VkDescriptorBufferBindingInfoEXT infos[2] = {binding_of(0x1000u, resources), binding_of(0x2000u, samplers)};
  CHECK(bound.bind(7u, infos, 2u) == av::Status::ok);
  std::uint64_t       address = 0u;
  VkBufferUsageFlags2 usage = 0u;
  CHECK(bound.binding(7u, 1u, address, usage));
  CHECK_EQ(address, 0x2000u);
  CHECK_EQ(usage, VkBufferUsageFlags2{samplers});
  CHECK(bound.binding(7u, 0u, address, usage));
  CHECK_EQ(address, 0x1000u);
  CHECK(!bound.binding(7u, 2u, address, usage));
  CHECK(!bound.binding(8u, 0u, address, usage));
  CHECK_EQ(bound.count(), 1u);
  CHECK(bound.invariants_hold()); }

TEST(bound_descriptor_buffers, a_later_bind_replaces_the_bindings_it_names_and_keeps_those_past_them)
{ av::HostHeap heap;
  BoundDescriptorBuffers bound(heap);
  const VkDescriptorBufferBindingInfoEXT three[3] = {binding_of(0x1000u, resources), binding_of(0x2000u, resources),
                                                     binding_of(0x3000u, samplers)};
  CHECK(bound.bind(7u, three, 3u) == av::Status::ok);
  const VkDescriptorBufferBindingInfoEXT one[1] = {binding_of(0x9000u, samplers)};
  CHECK(bound.bind(7u, one, 1u) == av::Status::ok);
  std::uint64_t       address = 0u;
  VkBufferUsageFlags2 usage = 0u;
  CHECK(bound.binding(7u, 0u, address, usage));
  CHECK_EQ(address, 0x9000u);
  CHECK(bound.binding(7u, 2u, address, usage));
  CHECK_EQ(address, 0x3000u);
  CHECK(bound.bind(7u, one, 0u) == av::Status::ok);
  CHECK(bound.binding(7u, 2u, address, usage));
  CHECK(bound.invariants_hold()); }

TEST(bound_descriptor_buffers, a_chained_usage_replaces_the_binding_s_own)
{ av::HostHeap heap;
  BoundDescriptorBuffers bound(heap);
  VkBufferUsageFlags2CreateInfo flags = {};
  flags.sType = VK_STRUCTURE_TYPE_BUFFER_USAGE_FLAGS_2_CREATE_INFO;
  flags.usage = VK_BUFFER_USAGE_2_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT;
  VkBufferCreateInfo unrelated = {};
  unrelated.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  unrelated.pNext = &flags;
  const VkDescriptorBufferBindingInfoEXT infos[1] = {binding_of(0x1000u, resources, &unrelated)};
  CHECK(bound.bind(7u, infos, 1u) == av::Status::ok);
  std::uint64_t       address = 0u;
  VkBufferUsageFlags2 usage = 0u;
  CHECK(bound.binding(7u, 0u, address, usage));
  CHECK_EQ(usage, VkBufferUsageFlags2{VK_BUFFER_USAGE_2_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT}); }

TEST(bound_descriptor_buffers, a_null_buffer_too_many_bindings_or_no_bindings_array_are_refused)
{ av::HostHeap heap;
  BoundDescriptorBuffers bound(heap);
  const VkDescriptorBufferBindingInfoEXT infos[BoundDescriptorBuffers::most_bindings + 1u] = {};
  CHECK(bound.bind(0u, infos, 1u) == av::Status::invalid_parameter);
  CHECK(bound.bind(7u, infos, BoundDescriptorBuffers::most_bindings + 1u) == av::Status::invalid_parameter);
  CHECK(bound.bind(7u, nullptr, 1u) == av::Status::invalid_parameter);
  CHECK(bound.bind(7u, nullptr, 0u) == av::Status::ok);
  CHECK_EQ(bound.count(), 0u);
  CHECK(bound.bind(7u, infos, BoundDescriptorBuffers::most_bindings) == av::Status::ok);
  CHECK(bound.invariants_hold()); }

TEST(bound_descriptor_buffers, a_forgotten_or_cleared_command_buffer_has_nothing_bound)
{ av::HostHeap heap;
  BoundDescriptorBuffers bound(heap);
  const VkDescriptorBufferBindingInfoEXT infos[1] = {binding_of(0x1000u, resources)};
  CHECK(bound.bind(7u, infos, 1u) == av::Status::ok);
  CHECK(bound.bind(8u, infos, 1u) == av::Status::ok);
  bound.forget(7u);
  std::uint64_t       address = 0u;
  VkBufferUsageFlags2 usage = 0u;
  CHECK(!bound.binding(7u, 0u, address, usage));
  CHECK(bound.binding(8u, 0u, address, usage));
  bound.forget(7u);
  bound.clear();
  CHECK(!bound.binding(8u, 0u, address, usage));
  CHECK_EQ(bound.count(), 0u);
  CHECK(bound.invariants_hold()); }
