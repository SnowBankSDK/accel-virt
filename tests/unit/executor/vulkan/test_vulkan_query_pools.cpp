#include "executor/vulkan/vulkan_query_pools.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::VulkanQueryPools;

namespace {

constexpr std::uint64_t pool = 0x50u;
constexpr std::uint64_t device = 0x1u;
constexpr VkQueryResultFlags wide = VK_QUERY_RESULT_64_BIT;
constexpr VkQueryResultFlags available = VK_QUERY_RESULT_WITH_AVAILABILITY_BIT;

VkQueryPoolCreateInfo pool_of(VkQueryType type, std::uint32_t queries, VkQueryPipelineStatisticFlags statistics = 0u)
{ VkQueryPoolCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  create.queryType = type;
  create.queryCount = queries;
  create.pipelineStatistics = statistics;
  return create; }

}

TEST(vulkan_query_pools, results_need_one_value_per_query_and_a_stride_in_whole_values)
{ av::MockPlatform platform;
  VulkanQueryPools pools(platform);
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_OCCLUSION, 4u)), av::Status::ok);
  CHECK(pools.results_fit(pool, 0u, 4u, 16u, 4u, 0u));
  CHECK(!pools.results_fit(pool, 0u, 4u, 15u, 4u, 0u));
  CHECK(!pools.results_fit(pool, 0u, 4u, 16u, 0u, 0u));
  CHECK(!pools.results_fit(pool, 0u, 4u, 64u, 6u, 0u));
  CHECK(pools.results_fit(pool, 0u, 4u, 32u, 8u, wide));
  CHECK(!pools.results_fit(pool, 0u, 4u, 32u, 4u, wide));
  CHECK(!pools.results_fit(pool, 0u, 4u, 31u, 8u, wide));
  CHECK(pools.results_fit(pool, 3u, 1u, 4u, 0u, 0u));
  CHECK(pools.invariants_hold()); }

TEST(vulkan_query_pools, a_stride_that_spreads_the_queries_past_the_buffer_is_refused)
{ av::MockPlatform platform;
  VulkanQueryPools pools(platform);
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_TIMESTAMP, 1000u)), av::Status::ok);
  CHECK(!pools.results_fit(pool, 0u, 1000u, 8u, 4096u, wide));
  CHECK(pools.results_fit(pool, 0u, 1000u, 999u * 4096u + 8u, 4096u, wide));
  CHECK(!pools.results_fit(pool, 0u, 1000u, 999u * 4096u + 7u, 4096u, wide));
  CHECK(!pools.results_fit(pool, 0u, 5u, ~std::uint64_t{0}, std::uint64_t{1} << 62u, wide)); }

TEST(vulkan_query_pools, availability_adds_a_value_the_stride_must_hold_and_statistics_count_their_bits)
{ av::MockPlatform platform;
  VulkanQueryPools pools(platform);
  const VkQueryPipelineStatisticFlags three = VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_VERTICES_BIT |
                                              VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT |
                                              VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_PIPELINE_STATISTICS, 8u, three)), av::Status::ok);
  CHECK(pools.results_fit(pool, 0u, 2u, 32u + 32u, 32u, wide | available));
  CHECK(!pools.results_fit(pool, 0u, 2u, 32u + 31u, 32u, wide | available));
  CHECK(!pools.results_fit(pool, 0u, 2u, 1024u, 24u, wide | available));
  CHECK(pools.results_fit(pool, 0u, 2u, 24u + 24u, 24u, wide));
  CHECK(pools.results_fit(pool, 0u, 1u, 12u, 0u, 0u));
  CHECK(!pools.results_fit(pool, 0u, 1u, 11u, 0u, 0u)); }

TEST(vulkan_query_pools, a_transform_feedback_query_writes_two_values)
{ av::MockPlatform platform;
  VulkanQueryPools pools(platform);
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT, 2u)), av::Status::ok);
  CHECK(pools.results_fit(pool, 0u, 1u, 8u, 0u, 0u));
  CHECK(!pools.results_fit(pool, 0u, 1u, 7u, 0u, 0u));
  CHECK(pools.results_fit(pool, 0u, 1u, 24u, 0u, wide | available));
  CHECK(!pools.results_fit(pool, 0u, 1u, 23u, 0u, wide | available)); }

TEST(vulkan_query_pools, queries_outside_the_pool_are_refused_for_reads_and_resets)
{ av::MockPlatform platform;
  VulkanQueryPools pools(platform);
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_OCCLUSION, 4u)), av::Status::ok);
  CHECK(pools.covers(pool, 0u, 4u));
  CHECK(pools.covers(pool, 3u, 1u));
  CHECK(pools.covers(pool, 3u, 0u));
  CHECK(!pools.covers(pool, 4u, 0u));
  CHECK(!pools.covers(pool, 2u, 3u));
  CHECK(!pools.covers(pool, 0xFFFFFFFFu, 2u));
  CHECK(!pools.covers(pool + 1u, 0u, 1u));
  CHECK(!pools.results_fit(pool, 2u, 3u, 1024u, 8u, wide));
  CHECK(!pools.results_fit(pool, 4u, 0u, 1024u, 8u, wide));
  CHECK(pools.results_fit(pool, 2u, 0u, 1u, 0u, 0u)); }

TEST(vulkan_query_pools, a_pool_whose_results_cannot_be_sized_a_status_read_and_an_empty_buffer_are_refused)
{ av::MockPlatform platform;
  VulkanQueryPools pools(platform);
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_PERFORMANCE_QUERY_KHR, 4u)), av::Status::ok);
  CHECK(!pools.results_fit(pool, 0u, 1u, 4096u, 0u, 0u));
  CHECK(pools.covers(pool, 0u, 4u));
  CHECK_STATUS(pools.take(pool + 1u, device, pool_of(VK_QUERY_TYPE_PIPELINE_STATISTICS, 4u)), av::Status::ok);
  CHECK(!pools.results_fit(pool + 1u, 0u, 1u, 4096u, 0u, 0u));
  CHECK_STATUS(pools.take(pool + 2u, device, pool_of(VK_QUERY_TYPE_OCCLUSION, 4u)), av::Status::ok);
  CHECK(!pools.results_fit(pool + 2u, 0u, 1u, 4096u, 0u, VK_QUERY_RESULT_WITH_STATUS_BIT_KHR));
  CHECK(!pools.results_fit(pool + 2u, 0u, 1u, 0u, 0u, 0u));
  CHECK_EQ(pools.count(), 3u); }

TEST(vulkan_query_pools, taking_again_replaces_a_pool_and_forgetting_drops_it)
{ av::MockPlatform platform;
  VulkanQueryPools pools(platform);
  CHECK_STATUS(pools.take(0u, device, pool_of(VK_QUERY_TYPE_OCCLUSION, 4u)), av::Status::invalid_parameter);
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_OCCLUSION, 4u)), av::Status::ok);
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_OCCLUSION, 2u)), av::Status::ok);
  CHECK_EQ(pools.count(), 1u);
  CHECK(!pools.covers(pool, 0u, 4u));
  CHECK(pools.covers(pool, 0u, 2u));
  pools.forget(pool);
  CHECK(!pools.covers(pool, 0u, 1u));
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_OCCLUSION, 2u)), av::Status::ok);
  CHECK_STATUS(pools.take(pool + 1u, device + 1u, pool_of(VK_QUERY_TYPE_OCCLUSION, 2u)), av::Status::ok);
  pools.forget_device(device);
  CHECK_EQ(pools.count(), 1u);
  CHECK(pools.covers(pool + 1u, 0u, 2u));
  CHECK(pools.invariants_hold()); }

TEST(vulkan_query_pools, a_recorded_query_takes_one_slot_per_view_from_its_index_in_a_pool_of_a_type_that_has_it)
{ av::MockPlatform platform;
  VulkanQueryPools pools(platform);
  CHECK_STATUS(pools.take(pool, device, pool_of(VK_QUERY_TYPE_OCCLUSION, 4u)), av::Status::ok);
  CHECK_STATUS(pools.take(pool + 1u, device, pool_of(VK_QUERY_TYPE_TIMESTAMP, 4u)), av::Status::ok);
  CHECK_STATUS(pools.take(pool + 2u, device, pool_of(VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR, 4u)), av::Status::ok);
  CHECK(pools.begins(pool, 3u, 1u));
  CHECK(pools.begins(pool, 2u, 2u));
  CHECK(!pools.begins(pool, 3u, 2u));
  CHECK(!pools.begins(pool, 1000000u, 1u));
  CHECK(!pools.begins(pool + 1u, 0u, 1u));
  CHECK(!pools.begins(pool + 2u, 0u, 1u));
  CHECK(pools.stamps(pool + 1u, 3u, 1u));
  CHECK(!pools.stamps(pool + 1u, 0x00FFFFFFu, 1u));
  CHECK(!pools.stamps(pool + 1u, 3u, 2u));
  CHECK(!pools.stamps(pool, 0u, 1u));
  CHECK(pools.describes(pool + 2u, 0u, 4u, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR));
  CHECK(!pools.describes(pool + 2u, 1u, 4u, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR));
  CHECK(!pools.describes(pool + 2u, 0u, 1u, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR));
  CHECK(!pools.describes(pool + 1u, 0u, 1u, VK_QUERY_TYPE_TIMESTAMP));
  CHECK(!pools.covers(pool, 0u, 0x10000000u));
  CHECK(pools.invariants_hold()); }
