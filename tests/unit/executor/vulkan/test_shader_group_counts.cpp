#include "executor/vulkan/shader_group_counts.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::ShaderGroupCounts;

namespace {

constexpr std::uint64_t pipeline = 0x60u;
constexpr std::uint64_t library = 0x70u;
constexpr std::uint64_t device = 0x1u;
constexpr std::uint32_t handle = 32u;

VkPipeline as_pipeline(std::uint64_t value) { return reinterpret_cast<VkPipeline>(static_cast<std::uintptr_t>(value)); }

}

TEST(shader_group_counts, a_read_of_groups_the_pipeline_has_into_room_for_each_handle_is_admitted)
{ av::MockPlatform platform;
  ShaderGroupCounts groups(platform);
  groups.handle_size(handle);
  CHECK_STATUS(groups.take(pipeline, device, 4u, nullptr, 0u), av::Status::ok);
  CHECK(groups.admits(pipeline, 0u, 4u, 4u * handle));
  CHECK(groups.admits(pipeline, 3u, 1u, handle));
  CHECK(!groups.admits(pipeline, 0u, 4u, 4u * handle - 1u));
  CHECK(!groups.admits(pipeline, 0u, 1000u, 64u));
  CHECK(!groups.admits(pipeline, 3u, 2u, 2u * handle));
  CHECK(!groups.admits(pipeline, 4u, 0u, handle));
  CHECK(!groups.admits(pipeline, 0xFFFFFFFFu, 2u, 2u * handle));
  CHECK(!groups.admits(pipeline, 0u, 0u, 0u));
  CHECK(!groups.admits(pipeline + 1u, 0u, 1u, handle));
  CHECK(groups.invariants_hold()); }

TEST(shader_group_counts, a_pipeline_holds_each_group_below_its_count_and_its_libraries_and_no_other)
{ av::MockPlatform platform;
  ShaderGroupCounts groups(platform);
  CHECK_STATUS(groups.take(library, device, 2u, nullptr, 0u), av::Status::ok);
  const VkPipeline libraries[1] = {as_pipeline(library)};
  CHECK_STATUS(groups.take(pipeline, device, 1u, libraries, 1u), av::Status::ok);
  CHECK(groups.holds(pipeline, 0u));
  CHECK(groups.holds(pipeline, 2u));
  CHECK(!groups.holds(pipeline, 3u));
  CHECK(!groups.holds(pipeline, 0xFFFFFFFFu));
  CHECK(groups.holds(library, 1u));
  CHECK(!groups.holds(library, 2u));
  CHECK(!groups.holds(pipeline + 1u, 0u));
  groups.forget(pipeline);
  CHECK(!groups.holds(pipeline, 0u)); }

TEST(shader_group_counts, a_handle_size_never_learnt_admits_nothing)
{ av::MockPlatform platform;
  ShaderGroupCounts groups(platform);
  CHECK_STATUS(groups.take(pipeline, device, 4u, nullptr, 0u), av::Status::ok);
  CHECK(!groups.admits(pipeline, 0u, 1u, 4096u));
  groups.handle_size(handle);
  CHECK(groups.admits(pipeline, 0u, 1u, 4096u)); }

TEST(shader_group_counts, a_pipeline_counts_the_groups_of_every_library_it_links)
{ av::MockPlatform platform;
  ShaderGroupCounts groups(platform);
  groups.handle_size(handle);
  CHECK_STATUS(groups.take(library, device, 3u, nullptr, 0u), av::Status::ok);
  const VkPipeline libraries[2] = {as_pipeline(library), as_pipeline(library)};
  CHECK_STATUS(groups.take(pipeline, device, 2u, libraries, 2u), av::Status::ok);
  CHECK(groups.admits(pipeline, 7u, 1u, handle));
  CHECK(!groups.admits(pipeline, 8u, 1u, handle));
  CHECK(groups.admits(library, 2u, 1u, handle));
  CHECK(!groups.admits(library, 3u, 1u, handle)); }

TEST(shader_group_counts, a_library_never_made_a_missing_library_array_and_a_count_past_32_bits_are_refused)
{ av::MockPlatform platform;
  ShaderGroupCounts groups(platform);
  const VkPipeline stranger[1] = {as_pipeline(0x99u)};
  CHECK_STATUS(groups.take(pipeline, device, 2u, stranger, 1u), av::Status::invalid_parameter);
  CHECK_STATUS(groups.take(pipeline, device, 2u, nullptr, 1u), av::Status::invalid_parameter);
  CHECK_STATUS(groups.take(0u, device, 2u, nullptr, 0u), av::Status::invalid_parameter);
  CHECK_STATUS(groups.take(library, device, 0xFFFFFFFFu, nullptr, 0u), av::Status::ok);
  const VkPipeline huge[1] = {as_pipeline(library)};
  CHECK_STATUS(groups.take(pipeline, device, 1u, huge, 1u), av::Status::invalid_parameter);
  CHECK_STATUS(groups.take(pipeline, device, 0u, huge, 1u), av::Status::ok);
  CHECK_EQ(groups.count(), 2u); }

TEST(shader_group_counts, taking_again_replaces_a_pipeline_and_forgetting_drops_it)
{ av::MockPlatform platform;
  ShaderGroupCounts groups(platform);
  groups.handle_size(handle);
  CHECK_STATUS(groups.take(pipeline, device, 4u, nullptr, 0u), av::Status::ok);
  CHECK_STATUS(groups.take(pipeline, device, 1u, nullptr, 0u), av::Status::ok);
  CHECK_EQ(groups.count(), 1u);
  CHECK(!groups.admits(pipeline, 1u, 1u, handle));
  groups.forget(pipeline);
  CHECK(!groups.admits(pipeline, 0u, 1u, handle));
  CHECK_STATUS(groups.take(pipeline, device, 1u, nullptr, 0u), av::Status::ok);
  CHECK_STATUS(groups.take(library, device + 1u, 1u, nullptr, 0u), av::Status::ok);
  groups.forget_device(device);
  CHECK_EQ(groups.count(), 1u);
  CHECK(groups.admits(library, 0u, 1u, handle));
  CHECK(groups.invariants_hold()); }
