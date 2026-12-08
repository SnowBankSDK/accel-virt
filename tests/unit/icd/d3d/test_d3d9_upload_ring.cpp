#include "harness/framework/test_registry.hpp"
#include "icd/d3d/d3d9_upload_ring.hpp"

#include <cstdint>

using av::d3d::D3d9UploadRing;

namespace {

constexpr std::uint32_t least = 4u << 20u;
constexpr std::uint64_t most = std::uint64_t{256} << 20u;

}

TEST(d3d9_upload_ring, a_write_of_nothing_or_of_more_than_the_largest_ring_is_never_held)
{ const D3d9UploadRing ring(least);
  CHECK(!ring.holds(0u));
  CHECK(ring.holds(1u));
  CHECK(ring.holds(most));
  CHECK(!ring.holds(most + 1u));
  CHECK(!ring.holds(std::uint64_t{0xFFFFFFFFu} * 255u)); }

TEST(d3d9_upload_ring, a_ring_with_no_buffer_yet_is_outgrown_by_any_write_and_starts_at_its_least_size)
{ D3d9UploadRing ring(least);
  CHECK(ring.outgrown_by(1u));
  CHECK_EQ(ring.grown_size(1u), least);
  CHECK_EQ(ring.grown_size(least), least);
  CHECK(ring.invariants_hold()); }

TEST(d3d9_upload_ring, a_draw_larger_than_the_ring_grows_it_to_the_next_power_of_two_up_to_the_largest)
{ D3d9UploadRing ring(least);
  ring.replace(7u, least);
  CHECK(!ring.outgrown_by(least));
  constexpr std::uint64_t fifty_thousand_triangles = 150000u * 32u;
  CHECK(ring.holds(fifty_thousand_triangles));
  CHECK(ring.outgrown_by(fifty_thousand_triangles));
  CHECK_EQ(ring.grown_size(fifty_thousand_triangles), 8u << 20u);
  CHECK_EQ(ring.grown_size(least + 1u), 8u << 20u);
  CHECK_EQ(ring.grown_size(most - 1u), static_cast<std::uint32_t>(most));
  CHECK_EQ(ring.grown_size(most), static_cast<std::uint32_t>(most));
  ring.replace(9u, ring.grown_size(fifty_thousand_triangles));
  CHECK_EQ(ring.id(), 9u);
  CHECK_EQ(ring.bytes(), 8u << 20u);
  CHECK(!ring.outgrown_by(fifty_thousand_triangles));
  bool discard = false;
  CHECK_EQ(ring.place(static_cast<std::uint32_t>(fifty_thousand_triangles), 16u, discard), 0u);
  CHECK(discard);
  CHECK(ring.invariants_hold()); }

TEST(d3d9_upload_ring, writes_follow_each_other_aligned_and_one_that_does_not_fit_the_rest_discards_from_the_start)
{ D3d9UploadRing ring(64u);
  ring.replace(3u, 64u);
  bool discard = false;
  CHECK_EQ(ring.place(10u, 16u, discard), 0u);
  CHECK(discard);
  CHECK_EQ(ring.place(10u, 16u, discard), 16u);
  CHECK(!discard);
  CHECK_EQ(ring.place(32u, 16u, discard), 32u);
  CHECK(!discard);
  CHECK(ring.invariants_hold());
  CHECK_EQ(ring.place(1u, 16u, discard), 0u);
  CHECK(discard);
  CHECK_EQ(ring.place(48u, 16u, discard), 16u);
  CHECK(!discard);
  CHECK_EQ(ring.place(1u, 16u, discard), 0u);
  CHECK(discard);
  CHECK(ring.invariants_hold()); }
