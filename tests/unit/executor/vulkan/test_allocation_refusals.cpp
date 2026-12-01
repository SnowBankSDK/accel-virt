#include "executor/vulkan/allocation_refusals.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::AllocationRefusals;

TEST(allocation_refusals, each_kind_counts_on_its_own_and_speaks_on_the_log_cadence)
{ AllocationRefusals refusals;
  std::uint64_t seen = 0u;
  CHECK(refusals.hear(0u, -2, seen));
  CHECK_EQ(seen, std::uint64_t{1});
  CHECK(refusals.hear(1u, -2, seen));
  CHECK_EQ(seen, std::uint64_t{1});
  CHECK(refusals.hear(0u, -1, seen));
  CHECK_EQ(seen, std::uint64_t{1});
  std::uint32_t spoken = 1u;
  for (std::uint32_t round = 1u; round < 128u; round++)
      if (refusals.hear(0u, -2, seen)) spoken++;
  CHECK_EQ(seen, std::uint64_t{128});
  CHECK_EQ(spoken, 5u); }

TEST(allocation_refusals, kinds_past_the_table_share_one_count_so_only_the_first_of_them_is_diagnosed)
{ AllocationRefusals refusals;
  std::uint64_t seen = 0u;
  for (std::uint32_t kind = 0u; kind < AllocationRefusals::kinds; kind++) {
      CHECK(refusals.hear(kind, -2, seen));
      CHECK_EQ(seen, std::uint64_t{1});
  }
  CHECK(refusals.hear(0u, -3, seen));
  CHECK_EQ(seen, std::uint64_t{1});
  CHECK(refusals.hear(1u, -3, seen));
  CHECK_EQ(seen, std::uint64_t{2});
  CHECK(refusals.hear(AllocationRefusals::kinds - 1u, -2, seen));
  CHECK_EQ(seen, std::uint64_t{2}); }
