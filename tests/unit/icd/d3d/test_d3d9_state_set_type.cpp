#include "harness/framework/test_registry.hpp"
#include "icd/d3d/d3d9_state_entry.hpp"
#include "icd/d3d/d3d9_state_set_type.hpp"

#include <cstdint>
#include <initializer_list>

using av::d3d::D3d9StateEntry;
using av::d3d::D3d9StateSetType;
using Kind = av::d3d::D3d9StateEntry::Kind;

namespace {

constexpr std::uint32_t all_states = 1u;
constexpr std::uint32_t pixel_states = 2u;
constexpr std::uint32_t vertex_states = 3u;
constexpr std::uint32_t rs_zenable = 7u;
constexpr std::uint32_t rs_shademode = 9u;
constexpr std::uint32_t rs_cullmode = 22u;
constexpr std::uint32_t rs_fogstart = 36u;
constexpr std::uint32_t rs_blendopalpha = 209u;
constexpr std::uint32_t rs_debug_monitor_token = 165u;
constexpr std::uint32_t tss_colorop = 1u;
constexpr std::uint32_t tss_dmapoffset = 31u;
constexpr std::uint32_t dmap_sampler = 256u;
constexpr std::uint32_t stage_vertex = 0u;
constexpr std::uint32_t stage_pixel = 1u;

D3d9StateEntry named(Kind kind, std::uint32_t a, std::uint32_t b = 0u)
{
    return D3d9StateEntry(kind, a, b, nullptr, 0u);
}

}

TEST(d3d9_state_set_type, only_all_pixel_and_vertex_are_types)
{
    CHECK(!D3d9StateSetType(0u).known());
    CHECK(D3d9StateSetType(all_states).known());
    CHECK(D3d9StateSetType(pixel_states).known());
    CHECK(D3d9StateSetType(vertex_states).known());
    CHECK(!D3d9StateSetType(4u).known());
    CHECK(!D3d9StateSetType(4u).holds(named(Kind::render, rs_zenable)));
}

TEST(d3d9_state_set_type, all_holds_every_state)
{
    const D3d9StateSetType all(all_states);
    CHECK(all.holds(named(Kind::render, rs_debug_monitor_token)));
    CHECK(all.holds(named(Kind::stream, 3u)));
    CHECK(all.holds(named(Kind::clip_plane, 2u)));
    CHECK(!all.holds(D3d9StateEntry()));
}

TEST(d3d9_state_set_type, pixel_and_vertex_split_render_states_samplers_shaders_and_constants)
{
    const D3d9StateSetType pixel(pixel_states);
    const D3d9StateSetType vertex(vertex_states);
    CHECK(pixel.holds(named(Kind::render, rs_zenable)));
    CHECK(!vertex.holds(named(Kind::render, rs_zenable)));
    CHECK(vertex.holds(named(Kind::render, rs_cullmode)));
    CHECK(!pixel.holds(named(Kind::render, rs_cullmode)));
    CHECK(pixel.holds(named(Kind::render, rs_shademode)) && vertex.holds(named(Kind::render, rs_shademode)));
    CHECK(pixel.holds(named(Kind::render, rs_fogstart)) && vertex.holds(named(Kind::render, rs_fogstart)));
    CHECK(pixel.holds(named(Kind::render, rs_blendopalpha)));
    CHECK(!pixel.holds(named(Kind::render, rs_debug_monitor_token)));
    CHECK(!vertex.holds(named(Kind::render, rs_debug_monitor_token)));
    CHECK(pixel.holds(named(Kind::stage, 0u, tss_colorop)));
    CHECK(!pixel.holds(named(Kind::stage, 0u, tss_dmapoffset)));
    CHECK(!vertex.holds(named(Kind::stage, 0u, tss_colorop)));
    CHECK(vertex.holds(named(Kind::stage, dmap_sampler, tss_dmapoffset)));
    CHECK(!pixel.holds(named(Kind::stage, dmap_sampler, tss_colorop)));
    CHECK(pixel.holds(named(Kind::pixel_shader, 0u)) && !vertex.holds(named(Kind::pixel_shader, 0u)));
    CHECK(vertex.holds(named(Kind::vertex_shader, 0u)) && !pixel.holds(named(Kind::vertex_shader, 0u)));
    CHECK(vertex.holds(named(Kind::declaration, 0u)));
    for (const Kind constant : {Kind::constant_f, Kind::constant_i, Kind::constant_b}) {
        CHECK(pixel.holds(named(constant, stage_pixel, 4u)) && !pixel.holds(named(constant, stage_vertex, 4u)));
        CHECK(vertex.holds(named(constant, stage_vertex, 4u)) && !vertex.holds(named(constant, stage_pixel, 4u)));
    }
    CHECK(!pixel.holds(named(Kind::texture, 0u)) && !vertex.holds(named(Kind::texture, 0u)));
    CHECK(!pixel.holds(named(Kind::stream, 0u)) && !vertex.holds(named(Kind::viewport, 0u)));
}
