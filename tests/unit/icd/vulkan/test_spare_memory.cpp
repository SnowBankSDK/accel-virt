#include "harness/framework/test_registry.hpp"
#include "icd/vulkan/spare_memory.hpp"

#include <cstdint>

using av::HostAllocation;
using av::icd::SpareMemory;

namespace {

alignas(16) unsigned char places[SpareMemory::most][16];

// The table only compares and hands back the addresses it is given.
HostAllocation &block(std::uint32_t at) { return *reinterpret_cast<HostAllocation *>(places[at]); }

}

TEST(spare_memory, a_kept_block_is_taken_once_by_its_exact_size_and_type_newest_first)
{ SpareMemory spares;
  spares.handed_out(1u, 4u);
  spares.handed_out(2u, 4u);
  spares.keep(block(0u), 1u, 100u);
  spares.keep(block(1u), 2u, 100u);
  CHECK(spares.invariants_hold());
  CHECK_EQ(spares.bytes(), 200u);
  CHECK(spares.holds(block(0u)));
  CHECK(!spares.holds(block(2u)));
  CHECK(spares.take(99u, 4u) == nullptr);
  CHECK(spares.take(100u, 5u) == nullptr);
  CHECK(spares.take(100u, 4u) == &block(1u));
  CHECK(spares.take(100u, 4u) == &block(0u));
  CHECK(spares.take(100u, 4u) == nullptr);
  CHECK_EQ(spares.bytes(), 0u);
  CHECK(spares.invariants_hold()); }

TEST(spare_memory, only_a_remembered_handle_of_a_bounded_size_is_kept)
{ SpareMemory spares;
  spares.handed_out(0u, 1u);
  CHECK(!spares.keeps(0u, 1u));
  CHECK(!spares.keeps(7u, 1u));
  spares.handed_out(7u, 1u);
  spares.handed_out(7u, 1u);
  CHECK(!spares.keeps(7u, 0u));
  CHECK(spares.keeps(7u, SpareMemory::most_of_one));
  CHECK(!spares.keeps(7u, SpareMemory::most_of_one + 1u));
  spares.forget(0u);
  spares.forget(8u);
  CHECK(spares.keeps(7u, 1u));
  spares.forget(7u);
  CHECK(!spares.keeps(7u, 1u));
  for (std::uint32_t at = 0u; at <= SpareMemory::remembered; at++) spares.handed_out(10u + at, 1u);
  CHECK(!spares.keeps(10u, 1u));
  CHECK(spares.keeps(11u, 1u));
  CHECK(spares.invariants_hold()); }

TEST(spare_memory, the_count_and_the_bytes_both_bound_it_and_clear_empties_it)
{ SpareMemory spares;
  CHECK(spares.oldest() == nullptr);
  spares.handed_out(1u, 0u);
  spares.keep(block(0u), 1u, SpareMemory::most_of_one);
  CHECK(spares.fits(SpareMemory::most_bytes - SpareMemory::most_of_one));
  CHECK(!spares.fits(SpareMemory::most_bytes - SpareMemory::most_of_one + 1u));
  CHECK(spares.oldest() == &block(0u));
  for (std::uint32_t at = 0u; at < SpareMemory::most; at++) {
      CHECK(spares.fits(1u));
      spares.keep(block(at), 1u, 1u); }
  CHECK(!spares.fits(1u));
  CHECK_EQ(spares.count(), SpareMemory::most);
  CHECK(spares.invariants_hold());
  spares.clear();
  CHECK_EQ(spares.count(), 0u);
  CHECK(!spares.keeps(1u, 1u));
  CHECK(spares.invariants_hold()); }
