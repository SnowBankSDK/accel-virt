#include "executor/d3d/d3d9_surface_rect.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::D3d9SurfaceRect;
using av::d3d9proto::Rect;

namespace {

constexpr std::int32_t wide = 64;
constexpr std::int32_t high = 32;
constexpr std::int32_t lowest = -2147483647 - 1;
constexpr std::int32_t highest = 2147483647;

bool fits(const Rect &rect)
{
    return D3d9SurfaceRect(rect).fits(static_cast<std::uint32_t>(wide), static_cast<std::uint32_t>(high));
}

}

TEST(d3d9_surface_rect, a_rect_up_to_the_surface_edges_fits)
{
    CHECK(fits(Rect{0, 0, wide, high}));
    CHECK(fits(Rect{wide - 1, high - 1, wide, high}));
    CHECK(fits(Rect{3, 5, 4, 6}));
}

TEST(d3d9_surface_rect, a_rect_one_texel_past_an_edge_or_before_the_origin_does_not_fit)
{
    CHECK(!fits(Rect{0, 0, wide + 1, high}));
    CHECK(!fits(Rect{0, 0, wide, high + 1}));
    CHECK(!fits(Rect{-1, 0, wide, high}));
    CHECK(!fits(Rect{0, -1, wide, high}));
}

TEST(d3d9_surface_rect, an_empty_or_upside_down_rect_does_not_fit)
{
    CHECK(!fits(Rect{4, 4, 4, 8}));
    CHECK(!fits(Rect{4, 4, 8, 4}));
    CHECK(!fits(Rect{8, 4, 4, 8}));
    CHECK(!fits(Rect{4, 8, 8, 4}));
}

TEST(d3d9_surface_rect, the_widest_rects_a_guest_can_send_do_not_fit)
{
    CHECK(!fits(Rect{lowest, 0, highest, highest}));
    CHECK(!fits(Rect{0, 0, highest, highest}));
    CHECK(!fits(Rect{lowest, lowest, 1, 1}));
    CHECK(!D3d9SurfaceRect(Rect{0, 0, 1, 1}).fits(0u, 0u));
    CHECK(D3d9SurfaceRect(Rect{0, 0, highest, highest}).fits(0xFFFFFFFFu, 0xFFFFFFFFu));
}
