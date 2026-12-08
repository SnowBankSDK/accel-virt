#include "harness/framework/test_registry.hpp"
#include "proto/resources/cl_rect_pitches.hpp"

#include <cstddef>
#include <cstdint>

using av::ClRectPitches;

namespace {
constexpr std::size_t most = ~std::size_t{0};
constexpr std::size_t half = std::size_t{1} << 63u;
}

TEST(cl_rect_pitches, a_pitch_of_zero_is_a_tight_row_and_a_slice_of_region_one_rows)
{ const std::size_t region[3] = {16u, 4u, 2u};
  const ClRectPitches tight(region, 0u, 0u);
  CHECK(tight.derived());
  CHECK(tight.whole_rows());
  CHECK_EQ(tight.row(), 16u);
  CHECK_EQ(tight.slice(), 64u);
  const ClRectPitches given(region, 48u, 1000u);
  CHECK_EQ(given.row(), 48u);
  CHECK_EQ(given.slice(), 1000u); }

TEST(cl_rect_pitches, the_slice_computed_for_a_row_pitch_is_region_one_rows_of_that_pitch)
{ const std::size_t region[3] = {16u, 4u, 2u};
  const ClRectPitches pitched(region, 32u, 0u);
  CHECK_EQ(pitched.row(), 32u);
  CHECK_EQ(pitched.slice(), 4u * 32u);
  CHECK(pitched.whole_rows()); }

TEST(cl_rect_pitches, a_pitch_that_cannot_hold_its_rows_is_not_whole_rows)
{ const std::size_t region[3] = {16u, 4u, 2u};
  CHECK(!ClRectPitches(region, 15u, 0u).whole_rows());
  CHECK(ClRectPitches(region, 15u, 0u).derived());
  CHECK(!ClRectPitches(region, 16u, 63u).whole_rows());
  CHECK(ClRectPitches(region, 16u, 64u).whole_rows()); }

TEST(cl_rect_pitches, a_slice_whose_computation_wraps_is_no_pitch_at_all)
{ const std::size_t two_rows[3] = {1u, 2u, 1u};
  const ClRectPitches wraps_to_zero(two_rows, half, 0u);
  CHECK(!wraps_to_zero.derived());
  CHECK(!wraps_to_zero.whole_rows());
  const std::size_t origin[3] = {0u, 0u, 0u};
  std::uint64_t first = 7u, end = 7u;
  CHECK(!wraps_to_zero.reach(origin, first, end));
  const ClRectPitches given_short(two_rows, half, 4096u);
  CHECK(!given_short.derived());
  CHECK(!given_short.whole_rows());
  const std::size_t three_rows[3] = {1u, 3u, 3u};
  CHECK(!ClRectPitches(three_rows, most / 2u, most).derived()); }

TEST(cl_rect_pitches, reaches_from_the_origin_to_the_last_row_of_the_last_slice)
{ const std::size_t region[3] = {16u, 4u, 2u};
  const std::size_t origin[3] = {3u, 2u, 1u};
  std::uint64_t first = 0u, end = 0u;
  CHECK(ClRectPitches(region, 32u, 256u).reach(origin, first, end));
  CHECK_EQ(first, 256u + 2u * 32u + 3u);
  CHECK_EQ(end, first + 256u + 3u * 32u + 16u);
  CHECK(ClRectPitches(region, 32u, 0u).reach(origin, first, end));
  CHECK_EQ(first, 128u + 2u * 32u + 3u);
  CHECK_EQ(end, first + 128u + 3u * 32u + 16u); }

TEST(cl_rect_pitches, an_origin_or_end_that_wraps_reaches_nowhere)
{ const std::size_t region[3] = {16u, 4u, 2u};
  const ClRectPitches pitches(region, 32u, 256u);
  std::uint64_t first = 0u, end = 0u;
  const std::size_t far_column[3] = {most, 0u, 0u};
  CHECK(!pitches.reach(far_column, first, end));
  const std::size_t far_row[3] = {0u, most, 0u};
  CHECK(!pitches.reach(far_row, first, end));
  const std::size_t far_slice[3] = {0u, 0u, most};
  CHECK(!pitches.reach(far_slice, first, end));
  const std::size_t near_end[3] = {most - 300u, 0u, 0u};
  CHECK(!pitches.reach(near_end, first, end));
  const std::size_t room[3] = {most - 400u, 0u, 0u};
  CHECK(pitches.reach(room, first, end));
  CHECK_EQ(end, most - 400u + 256u + 96u + 16u); }
