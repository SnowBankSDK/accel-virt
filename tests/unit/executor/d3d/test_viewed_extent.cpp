#include "executor/d3d/viewed_extent.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::ViewedExtent;

namespace {

constexpr std::uint32_t on_buffer = 1u;
constexpr std::uint32_t on_2d = 3u;
constexpr std::uint32_t on_3d = 4u;
constexpr std::uint8_t  no = ViewedExtent::absent;
constexpr std::uint32_t every = ViewedExtent::remaining;

constexpr ViewedExtent::Members array_view = {on_2d, 0u, 1u, 2u, 3u, 4u, ViewedExtent::Span::slices};
constexpr ViewedExtent::Members cube_view = {on_2d, 0u, 1u, no, no, no, ViewedExtent::Span::cube};
constexpr ViewedExtent::Members cubes_view = {on_2d, 0u, 1u, 2u, 3u, no, ViewedExtent::Span::cubes};
constexpr ViewedExtent::Members depth_view = {on_3d, 0u, no, 1u, 2u, no, ViewedExtent::Span::depth};

}

TEST(viewed_extent, elements_fit_up_to_the_last_whole_one_and_never_wrap)
{ const ViewedExtent buffer(on_buffer, 100u, 1u, 1u, 1u, 1u);
  CHECK(buffer.holds_elements(0u, 25u, 4u));
  CHECK(buffer.holds_elements(24u, 1u, 4u));
  CHECK(buffer.holds_elements(25u, 0u, 4u));
  CHECK(!buffer.holds_elements(24u, 2u, 4u));
  CHECK(!buffer.holds_elements(26u, 0u, 4u));
  CHECK(!buffer.holds_elements(0u, 4u, 26u));
  CHECK(!buffer.holds_elements(1u, 4u, 25u));
  CHECK(!buffer.holds_elements(~0ull, 2u, 4u));
  CHECK(!buffer.holds_elements(2u, ~0ull, 4u));
  CHECK(!buffer.holds_elements(0u, 1u, 0u)); }

TEST(viewed_extent, mips_slices_and_planes_lie_inside_the_resource_and_a_count_of_every_takes_the_rest)
{ const ViewedExtent texture(on_2d, 0u, 4u, 6u, 1u, 2u);
  const std::uint32_t whole[] = {0u, 4u, 0u, 6u, 1u};
  const std::uint32_t rest[] = {3u, every, 5u, every, 0u};
  CHECK(texture.holds(array_view, whole));
  CHECK(texture.holds(array_view, rest));
  const std::uint32_t refused[][5] = {{4u, every, 0u, 1u, 0u}, {1u, 4u, 0u, 1u, 0u},       {0u, 0u, 0u, 1u, 0u},
                                      {0u, 1u, 6u, every, 0u}, {0u, 1u, 5u, 2u, 0u},        {0u, 1u, 0u, 0u, 0u},
                                      {0u, 1u, 0u, 1u, 2u},    {0xFFFFFFFFu, 2u, 0u, 1u, 0u}, {0u, 1u, 0xFFFFFFFFu, 2u, 0u}};
  for (const auto &args : refused) CHECK(!texture.holds(array_view, args));
  const ViewedExtent volume(on_3d, 0u, 4u, 1u, 8u, 1u);
  CHECK(!volume.holds(array_view, whole)); }

TEST(viewed_extent, a_cube_needs_six_slices_and_a_cube_array_whole_cubes)
{ const ViewedExtent six(on_2d, 0u, 1u, 6u, 1u, 1u);
  const ViewedExtent five(on_2d, 0u, 1u, 5u, 1u, 1u);
  const ViewedExtent fourteen(on_2d, 0u, 1u, 14u, 1u, 1u);
  const std::uint32_t one_mip[] = {0u, 1u, 0u, 1u};
  CHECK(six.holds(cube_view, one_mip));
  CHECK(!five.holds(cube_view, one_mip));
  const std::uint32_t two_from_two[] = {0u, 1u, 2u, 2u};
  const std::uint32_t three[] = {0u, 1u, 0u, 3u};
  const std::uint32_t rest_from_two[] = {0u, 1u, 2u, every};
  const std::uint32_t rest_from_one[] = {0u, 1u, 1u, every};
  CHECK(fourteen.holds(cubes_view, two_from_two));
  CHECK(!fourteen.holds(cubes_view, three));
  CHECK(fourteen.holds(cubes_view, rest_from_two));
  CHECK(!fourteen.holds(cubes_view, rest_from_one));
  CHECK(!five.holds(cubes_view, one_mip)); }

TEST(viewed_extent, a_volume_s_depth_slices_shrink_with_its_mip)
{ const ViewedExtent volume(on_3d, 0u, 4u, 1u, 8u, 1u);
  const std::uint32_t top[] = {0u, 0u, 8u};
  const std::uint32_t second[] = {1u, 0u, 4u};
  const std::uint32_t second_too_deep[] = {1u, 0u, 5u};
  const std::uint32_t last[] = {3u, 0u, every};
  const std::uint32_t last_past[] = {3u, 1u, 1u};
  const std::uint32_t mip_past[] = {4u, 0u, 1u};
  CHECK(volume.holds(depth_view, top));
  CHECK(volume.holds(depth_view, second));
  CHECK(!volume.holds(depth_view, second_too_deep));
  CHECK(volume.holds(depth_view, last));
  CHECK(!volume.holds(depth_view, last_past));
  CHECK(!volume.holds(depth_view, mip_past)); }
