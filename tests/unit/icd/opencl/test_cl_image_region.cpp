#include "harness/framework/test_registry.hpp"
#include "icd/opencl/cl_image_region.hpp"

#include <cstddef>
#include <cstdint>

using av::clicd::ClImageRegion;

namespace {
constexpr std::size_t origin[3] = {5u, 7u, 2u};
constexpr std::size_t extent[3] = {10u, 4u, 3u};
constexpr std::size_t no_origin[3] = {0u, 0u, 0u};
}

TEST(cl_image_region, tight_pitches_are_the_rows_and_slices_of_the_region_itself)
{ const ClImageRegion region(CL_MEM_OBJECT_IMAGE3D, origin, extent, 0u, 0u, 4u);
  CHECK(region.valid());
  CHECK_EQ(region.width(), 10u);
  CHECK_EQ(region.rows(), 4u);
  CHECK_EQ(region.slices(), 3u);
  CHECK_EQ(region.element_bytes(), 4u);
  CHECK_EQ(region.row_bytes(), 40u);
  CHECK_EQ(region.row_pitch(), 40u);
  CHECK_EQ(region.slice_pitch(), 160u);
  CHECK(region.rows_packed());
  CHECK_EQ(region.row_offset(2u, 1u), 160u + 80u); }

TEST(cl_image_region, a_pitch_wider_than_a_row_leaves_a_gap_and_is_what_rows_are_found_by)
{ const ClImageRegion region(CL_MEM_OBJECT_IMAGE3D, origin, extent, 64u, 0u, 4u);
  CHECK(region.valid());
  CHECK(!region.rows_packed());
  CHECK_EQ(region.row_pitch(), 64u);
  CHECK_EQ(region.slice_pitch(), 256u);
  CHECK_EQ(region.row_offset(3u, 2u), 2u * 256u + 3u * 64u);
  const ClImageRegion sliced(CL_MEM_OBJECT_IMAGE3D, origin, extent, 64u, 1000u, 4u);
  CHECK(sliced.valid());
  CHECK_EQ(sliced.slice_pitch(), 1000u);
  CHECK_EQ(sliced.row_offset(1u, 1u), 1000u + 64u); }

TEST(cl_image_region, a_texel_of_the_region_is_found_in_the_image_from_the_origin)
{ const ClImageRegion region(CL_MEM_OBJECT_IMAGE3D, origin, extent, 0u, 0u, 4u);
  std::size_t at[3] = {};
  region.origin_of(3u, 1u, 2u, at);
  CHECK_EQ(at[0], 8u);
  CHECK_EQ(at[1], 8u);
  CHECK_EQ(at[2], 4u); }

TEST(cl_image_region, a_region_of_nothing_or_of_no_element_size_is_refused)
{ CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, origin, extent, 0u, 0u, 0u).valid());
  const std::size_t flat_x[3] = {0u, 4u, 1u}, flat_y[3] = {4u, 0u, 1u}, flat_z[3] = {4u, 4u, 0u};
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, flat_x, 0u, 0u, 4u).valid());
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, flat_y, 0u, 0u, 4u).valid());
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, flat_z, 0u, 0u, 4u).valid()); }

TEST(cl_image_region, a_pitch_too_small_for_what_it_must_hold_is_refused)
{
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, origin, extent, 39u, 0u, 4u).valid());
  CHECK(ClImageRegion(CL_MEM_OBJECT_IMAGE3D, origin, extent, 40u, 0u, 4u).valid());
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, origin, extent, 0u, 159u, 4u).valid());
  CHECK(ClImageRegion(CL_MEM_OBJECT_IMAGE3D, origin, extent, 0u, 160u, 4u).valid()); }

TEST(cl_image_region, extents_whose_bytes_do_not_fit_a_size_are_refused_rather_than_wrapped)
{ const std::size_t huge = ~std::size_t{0} / 2u;
  const std::size_t wide[3] = {huge, 1u, 1u};
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, wide, 0u, 0u, 4u).valid());
  const std::size_t tall[3] = {1024u, huge, 1u};
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, tall, 0u, 0u, 4u).valid());
  const std::size_t deep[3] = {1024u, 1024u, huge};
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, deep, 0u, 0u, 4u).valid()); }

TEST(cl_image_region, a_point_is_found_at_the_layouts_own_pitches)
{ const ClImageRegion region(CL_MEM_OBJECT_IMAGE3D, no_origin, extent, 64u, 512u, 4u);
  const std::size_t   point[3] = {3u, 2u, 1u};
  std::size_t         offset = 0u;
  CHECK(region.offset_of(point, offset));
  CHECK_EQ(offset, 512u + 2u * 64u + 3u * 4u);
  const ClImageRegion tight(CL_MEM_OBJECT_IMAGE3D, no_origin, extent, 0u, 0u, 4u);
  CHECK(tight.offset_of(point, offset));
  CHECK_EQ(offset, 160u + 2u * 40u + 12u); }

TEST(cl_image_region, a_point_past_what_a_size_reaches_is_not_found)
{ const ClImageRegion region(CL_MEM_OBJECT_IMAGE3D, no_origin, extent, 64u, 512u, 4u);
  std::size_t         offset = 7u;
  const std::size_t   slices[3] = {0u, 0u, SIZE_MAX / 256u};
  const std::size_t   rows[3] = {0u, SIZE_MAX / 32u, 0u};
  const std::size_t   texels[3] = {SIZE_MAX / 2u, 0u, 0u};
  CHECK(!region.offset_of(slices, offset));
  CHECK(!region.offset_of(rows, offset));
  CHECK(!region.offset_of(texels, offset));
  const std::size_t   rows_and_slices[3] = {0u, SIZE_MAX / 128u, SIZE_MAX / 512u};
  CHECK(!region.offset_of(rows_and_slices, offset));
  const std::size_t   all_three[3] = {SIZE_MAX / 4u, SIZE_MAX / 128u, 0u};
  CHECK(!region.offset_of(all_three, offset)); }

TEST(cl_image_region, a_slice_is_whole_rows_only_at_a_multiple_of_the_row_pitch)
{ CHECK(ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, extent, 64u, 512u, 4u).slices_are_whole_rows());
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, extent, 64u, 520u, 4u).slices_are_whole_rows());
  CHECK(ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, extent, 0u, 0u, 4u).slices_are_whole_rows());
  const std::size_t nothing[3] = {0u, 4u, 3u};
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE3D, no_origin, nothing, 0u, 0u, 4u).slices_are_whole_rows()); }

TEST(cl_image_region, a_1d_image_array_has_its_layers_in_rows_a_slice_pitch_apart)
{ const std::size_t   layers[3] = {16u, 4u, 1u};
  const ClImageRegion region(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, layers, 256u, 512u, 16u);
  CHECK(region.valid());
  CHECK_EQ(region.rows(), 4u);
  CHECK_EQ(region.slices(), 1u);
  CHECK_EQ(region.row_bytes(), 256u);
  CHECK_EQ(region.row_pitch(), 512u);
  CHECK_EQ(region.slice_pitch(), 2048u);
  CHECK(!region.rows_packed());
  CHECK_EQ(region.row_offset(1u, 0u), 512u);
  CHECK_EQ(region.row_offset(3u, 0u), 1536u);
  CHECK(region.slices_are_whole_rows());
  const ClImageRegion packed(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, layers, 0u, 0u, 16u);
  CHECK(packed.valid());
  CHECK_EQ(packed.row_pitch(), 256u);
  CHECK_EQ(packed.slice_pitch(), 1024u);
  CHECK(packed.rows_packed());
  const ClImageRegion by_row(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, layers, 300u, 0u, 16u);
  CHECK(by_row.valid());
  CHECK_EQ(by_row.row_pitch(), 300u);
  CHECK_EQ(by_row.row_offset(2u, 0u), 600u); }

TEST(cl_image_region, a_1d_image_array_takes_any_slice_pitch_from_one_row_up_and_no_second_slice)
{ const std::size_t layers[3] = {16u, 4u, 1u};
  CHECK(ClImageRegion(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, layers, 256u, 300u, 16u).valid());
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE2D_ARRAY, no_origin, layers, 256u, 300u, 16u).valid());
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, layers, 300u, 299u, 16u).valid());
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, layers, 0u, 255u, 16u).valid());
  CHECK(ClImageRegion(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, layers, 0u, 256u, 16u).valid());
  const std::size_t two[3] = {16u, 4u, 2u};
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, two, 0u, 0u, 16u).valid());
  const std::size_t many[3] = {1u, ~std::size_t{0} / 2u, 1u};
  CHECK(!ClImageRegion(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, many, 0u, 16u, 4u).valid());
  CHECK(ClImageRegion(CL_MEM_OBJECT_IMAGE1D_ARRAY, no_origin, many, 0u, 0u, 1u).valid()); }
