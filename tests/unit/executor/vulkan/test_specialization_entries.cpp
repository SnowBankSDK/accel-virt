#include "executor/vulkan/specialization_entries.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::SpecializationEntries;

namespace {

const std::uint8_t data[16] = {};

VkSpecializationInfo info_of(const VkSpecializationMapEntry *entries, std::uint32_t count, std::size_t bytes)
{ VkSpecializationInfo info = {};
  info.mapEntryCount = count;
  info.pMapEntries = entries;
  info.dataSize = bytes;
  info.pData = bytes != 0u ? data : nullptr;
  return info; }

}

TEST(specialization_entries, entries_inside_the_data_with_distinct_ids_are_admitted)
{ av::MockPlatform platform;
  SpecializationEntries entries(platform);
  const VkSpecializationMapEntry map[3] = {{0u, 0u, 4u}, {1u, 4u, 8u}, {7u, 12u, 4u}};
  const VkSpecializationInfo info = info_of(map, 3u, 16u);
  CHECK(entries.admits(&info));
  CHECK(entries.admits(nullptr));
  const VkSpecializationInfo empty = info_of(nullptr, 0u, 0u);
  CHECK(entries.admits(&empty));
  CHECK(entries.invariants_hold()); }

TEST(specialization_entries, an_entry_that_reads_past_the_data_is_refused)
{ av::MockPlatform platform;
  SpecializationEntries entries(platform);
  const VkSpecializationMapEntry past[1] = {{0u, 12u, 8u}};
  const VkSpecializationInfo info = info_of(past, 1u, 16u);
  CHECK(!entries.admits(&info));
  const VkSpecializationMapEntry at_end[1] = {{0u, 16u, 0u}};
  const VkSpecializationInfo end = info_of(at_end, 1u, 16u);
  CHECK(!entries.admits(&end));
  const VkSpecializationMapEntry without_data[1] = {{0u, 0u, 4u}};
  const VkSpecializationInfo none = info_of(without_data, 1u, 0u);
  CHECK(!entries.admits(&none)); }

TEST(specialization_entries, an_offset_and_size_that_wrap_are_refused)
{ av::MockPlatform platform;
  SpecializationEntries entries(platform);
  const VkSpecializationMapEntry huge[1] = {{0u, 8u, ~std::size_t{0} - 4u}};
  const VkSpecializationInfo info = info_of(huge, 1u, 16u);
  CHECK(!entries.admits(&info));
  const VkSpecializationMapEntry far[1] = {{0u, 0xFFFFFFFFu, 2u}};
  const VkSpecializationInfo wrapped = info_of(far, 1u, 16u);
  CHECK(!entries.admits(&wrapped)); }

TEST(specialization_entries, a_repeated_constant_id_is_refused_in_short_and_long_maps)
{ av::MockPlatform platform;
  SpecializationEntries entries(platform);
  const VkSpecializationMapEntry twice[3] = {{5u, 0u, 4u}, {6u, 4u, 4u}, {5u, 8u, 4u}};
  const VkSpecializationInfo info = info_of(twice, 3u, 16u);
  CHECK(!entries.admits(&info));
  VkSpecializationMapEntry many[40] = {};
  for (std::uint32_t at = 0u; at < 40u; at++) many[at] = {at, 0u, 4u};
  const VkSpecializationInfo distinct = info_of(many, 40u, 16u);
  CHECK(entries.admits(&distinct));
  many[39].constantID = 3u;
  const VkSpecializationInfo repeated = info_of(many, 40u, 16u);
  CHECK(!entries.admits(&repeated));
  CHECK(entries.invariants_hold());
  many[39].constantID = 39u;
  CHECK(entries.admits(&distinct)); }

TEST(specialization_entries, a_count_or_size_without_its_array_is_refused)
{ av::MockPlatform platform;
  SpecializationEntries entries(platform);
  const VkSpecializationInfo no_entries = info_of(nullptr, 2u, 16u);
  CHECK(!entries.admits(&no_entries));
  VkSpecializationInfo no_data = info_of(nullptr, 0u, 16u);
  no_data.pData = nullptr;
  CHECK(!entries.admits(&no_data)); }
