#include "executor/vulkan/dynamic_buffer_ranges.hpp"
#include "executor/vulkan/vulkan_addresses.hpp"
#include "executor/vulkan/vulkan_set_layouts.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::DynamicBufferRanges;
using av::VulkanAddresses;
using av::VulkanSetLayout;
using av::VulkanSetLayouts;

namespace {

constexpr std::uint64_t device = 0x1u;
constexpr std::uint64_t small = 0xB1u;
constexpr std::uint64_t large = 0xB2u;
constexpr std::uint64_t dynamic_layout = 0x10u;
constexpr std::uint64_t plain_layout = 0x11u;
constexpr std::uint64_t first_set = 0x30u;
constexpr std::uint64_t second_set = 0x31u;
constexpr std::uint64_t plain_set = 0x32u;
constexpr std::uint64_t unkept_set = 0x33u;

template <typename H>
H handle_of(std::uint64_t number)
{ return reinterpret_cast<H>(number); }

VkDescriptorSetLayoutBinding binding_of(std::uint32_t binding, VkDescriptorType type, std::uint32_t count)
{ VkDescriptorSetLayoutBinding named = {};
  named.binding = binding;
  named.descriptorType = type;
  named.descriptorCount = count;
  named.stageFlags = VK_SHADER_STAGE_ALL;
  return named; }

class Rig {
public:
    Rig() : addresses_(platform_), layouts_(platform_), ranges_(platform_, addresses_, layouts_)
    {
        CHECK(addresses_.note_extent(device, small, 4096u));
        CHECK(addresses_.note_extent(device, large, 1u << 20));
        const VkDescriptorSetLayoutBinding dynamic[3] = {binding_of(0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u),
                                                         binding_of(1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2u),
                                                         binding_of(3u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1u)};
        const VkDescriptorSetLayoutBinding plain[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u)};
        layout(dynamic_layout, dynamic, 3u);
        layout(plain_layout, plain, 1u);
        CHECK_STATUS(layouts_.make_room(4u), av::Status::ok);
        set(first_set, dynamic_layout);
        set(second_set, dynamic_layout);
        set(plain_set, plain_layout);
        CHECK_STATUS(layouts_.take_set(unkept_set, *layouts_.layout(dynamic_layout), 0u), av::Status::ok);
    }

    DynamicBufferRanges &ranges() { return ranges_; }
    VulkanAddresses     &addresses() { return addresses_; }

    void write(std::uint64_t target, std::uint32_t binding, std::uint32_t element, VkDescriptorType type,
               std::uint64_t buffer, VkDeviceSize offset, VkDeviceSize range)
    { const VkDescriptorBufferInfo info = {handle_of<VkBuffer>(buffer), offset, range};
      VkWriteDescriptorSet write = {};
      write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      write.dstSet = handle_of<VkDescriptorSet>(target);
      write.dstBinding = binding;
      write.dstArrayElement = element;
      write.descriptorCount = 1u;
      write.descriptorType = type;
      write.pBufferInfo = &info;
      ranges_.written(&write, 1u); }

    bool bound(std::uint64_t target, const std::uint32_t *offsets, std::uint32_t count)
    { const VkDescriptorSet sets[1] = {handle_of<VkDescriptorSet>(target)};
      return ranges_.bound(sets, 1u, offsets, count); }

private:
    void layout(std::uint64_t made, const VkDescriptorSetLayoutBinding *bindings, std::uint32_t count)
    { VkDescriptorSetLayoutCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
      create.bindingCount = count;
      create.pBindings = bindings;
      VulkanSetLayout *prepared = nullptr;
      CHECK_STATUS(layouts_.prepare(device, create, prepared), av::Status::ok);
      CHECK_STATUS(layouts_.take_layout(made, prepared), av::Status::ok); }

    void set(std::uint64_t made, std::uint64_t layout)
    { CHECK_STATUS(layouts_.take_set(made, *layouts_.layout(layout), 0u), av::Status::ok);
      CHECK_STATUS(ranges_.take(made, device), av::Status::ok); }

    av::MockPlatform    platform_;
    VulkanAddresses     addresses_;
    VulkanSetLayouts    layouts_;
    DynamicBufferRanges ranges_;
};

}

TEST(dynamic_buffer_ranges, a_bind_moves_each_dynamic_range_by_its_offset_and_must_keep_it_inside_its_buffer)
{ Rig rig;
  rig.write(first_set, 1u, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, small, 0u, 256u);
  rig.write(first_set, 1u, 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, small, 256u, VK_WHOLE_SIZE);
  const std::uint32_t inside[3] = {4096u - 256u, 0u, 0xFFFFFFFFu};
  const std::uint32_t past_end[3] = {4096u - 255u, 0u, 0u};
  const std::uint32_t whole_moved[3] = {0u, 1u, 0u};
  CHECK(rig.bound(first_set, inside, 3u));
  CHECK(!rig.bound(first_set, past_end, 3u));
  CHECK(!rig.bound(first_set, whole_moved, 3u));
  rig.write(first_set, 3u, 0u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, large, 0u, 4096u);
  CHECK(!rig.bound(first_set, inside, 3u));
  const std::uint32_t storage_inside[3] = {0u, 0u, (1u << 20) - 4096u};
  CHECK(rig.bound(first_set, storage_inside, 3u));
  CHECK(rig.ranges().invariants_hold()); }

TEST(dynamic_buffer_ranges, a_range_of_a_buffer_that_is_gone_or_an_offset_that_wraps_is_refused)
{ Rig rig;
  rig.write(first_set, 1u, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, small, 4000u, 96u);
  const std::uint32_t none[3] = {};
  CHECK(rig.bound(first_set, none, 3u));
  rig.addresses().forget_buffer(small);
  CHECK(!rig.bound(first_set, none, 3u));
  rig.write(first_set, 1u, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, large, ~std::uint64_t{0} - 4u, 4u);
  const std::uint32_t wraps[3] = {8u, 0u, 0u};
  CHECK(!rig.bound(first_set, wraps, 3u));
  rig.write(first_set, 1u, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 0u, 0u, VK_WHOLE_SIZE);
  CHECK(rig.bound(first_set, wraps, 3u)); }

TEST(dynamic_buffer_ranges, sets_take_their_offsets_in_order_and_a_set_never_kept_is_refused)
{ Rig rig;
  rig.write(second_set, 1u, 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, small, 0u, 4096u);
  const VkDescriptorSet sets[3] = {handle_of<VkDescriptorSet>(plain_set), handle_of<VkDescriptorSet>(first_set),
                                   handle_of<VkDescriptorSet>(second_set)};
  const std::uint32_t zeros[6] = {};
  const std::uint32_t moved_second[6] = {0u, 0u, 0u, 0u, 4u, 0u};
  const std::uint32_t moved_first[6] = {0u, 4u, 0u, 0u, 0u, 0u};
  CHECK(rig.ranges().bound(sets, 3u, zeros, 6u));
  CHECK(!rig.ranges().bound(sets, 3u, moved_second, 6u));
  CHECK(rig.ranges().bound(sets, 3u, moved_first, 6u));
  CHECK(!rig.ranges().bound(sets, 3u, zeros, 5u));
  CHECK(!rig.ranges().bound(sets, 3u, nullptr, 6u));
  CHECK(rig.ranges().bound(sets, 1u, nullptr, 0u));
  CHECK(!rig.bound(unkept_set, zeros, 3u));
  CHECK_EQ(rig.ranges().sets(), 2u); }

TEST(dynamic_buffer_ranges, a_copy_carries_ranges_and_a_template_s_writes_land_only_when_committed)
{ Rig rig;
  rig.write(first_set, 1u, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, small, 0u, 256u);
  VkCopyDescriptorSet copy = {};
  copy.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
  copy.srcSet = handle_of<VkDescriptorSet>(first_set);
  copy.srcBinding = 1u;
  copy.dstSet = handle_of<VkDescriptorSet>(second_set);
  copy.dstBinding = 1u;
  copy.dstArrayElement = 1u;
  copy.descriptorCount = 1u;
  rig.ranges().copied(&copy, 1u);
  const std::uint32_t second_moved[3] = {0u, 4096u - 255u, 0u};
  CHECK(!rig.bound(second_set, second_moved, 3u));
  CHECK_STATUS(rig.ranges().stage(second_set, 1u, 1u, large, 0u, 256u), av::Status::ok);
  CHECK_STATUS(rig.ranges().stage(second_set, 0u, 0u, small, 0u, 4096u), av::Status::ok);
  CHECK_EQ(rig.ranges().staged(), 1u);
  CHECK(!rig.bound(second_set, second_moved, 3u));
  rig.ranges().drop();
  CHECK_EQ(rig.ranges().staged(), 0u);
  rig.ranges().commit();
  CHECK(!rig.bound(second_set, second_moved, 3u));
  CHECK_STATUS(rig.ranges().stage(second_set, 1u, 1u, large, 0u, 256u), av::Status::ok);
  rig.ranges().commit();
  CHECK(rig.bound(second_set, second_moved, 3u));
  CHECK_EQ(rig.ranges().staged(), 0u); }

TEST(dynamic_buffer_ranges, a_forgotten_set_or_device_holds_nothing_and_a_set_taken_again_starts_unwritten)
{ Rig rig;
  rig.write(first_set, 1u, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, small, 0u, 256u);
  const std::uint32_t far[3] = {8192u, 0u, 0u};
  CHECK(!rig.bound(first_set, far, 3u));
  CHECK_STATUS(rig.ranges().take(first_set, device), av::Status::ok);
  CHECK(rig.bound(first_set, far, 3u));
  CHECK_STATUS(rig.ranges().take(0x99u, device), av::Status::invalid_parameter);
  rig.ranges().forget(first_set);
  CHECK(!rig.bound(first_set, far, 3u));
  CHECK_EQ(rig.ranges().sets(), 1u);
  rig.ranges().forget_device(device + 1u);
  CHECK_EQ(rig.ranges().sets(), 1u);
  rig.ranges().forget_device(device);
  CHECK_EQ(rig.ranges().sets(), 0u);
  CHECK_STATUS(rig.ranges().stage(second_set, 1u, 0u, small, 0u, 4u), av::Status::ok);
  CHECK_EQ(rig.ranges().staged(), 0u);
  rig.ranges().clear();
  CHECK(rig.ranges().invariants_hold()); }
