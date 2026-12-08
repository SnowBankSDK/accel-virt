#include "executor/d3d/d3d9_register_file.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <initializer_list>

using av::D3d9RegisterFile;

namespace {

constexpr std::uint32_t temp = 0u, input = 1u, constant = 2u, address = 3u, rasterizer = 4u, output = 6u;
constexpr std::uint32_t integer = 7u, color = 8u, depth = 9u, sampler = 10u, constant_2 = 11u, boolean = 14u;
constexpr std::uint32_t loop = 15u, misc = 17u, label = 18u, predicate = 19u;

bool holds_exactly(const D3d9RegisterFile &file, std::uint32_t type, std::uint32_t count)
{
    return (count == 0u || file.holds(type, count - 1u)) && !file.holds(type, count);
}

}

TEST(d3d9_register_file, a_vertex_shader_has_the_registers_of_its_model_and_no_more)
{
    const D3d9RegisterFile vs_1_1(0xfffe0101u);
    CHECK(holds_exactly(vs_1_1, temp, 12u));
    CHECK(holds_exactly(vs_1_1, input, 16u));
    CHECK(holds_exactly(vs_1_1, constant, 256u));
    CHECK(holds_exactly(vs_1_1, address, 1u));
    CHECK(holds_exactly(vs_1_1, rasterizer, 3u));
    CHECK(holds_exactly(vs_1_1, output, 8u));
    CHECK(holds_exactly(vs_1_1, integer, 0u));
    CHECK(holds_exactly(vs_1_1, sampler, 0u));
    const D3d9RegisterFile vs_2_0(0xfffe0200u);
    CHECK(holds_exactly(vs_2_0, temp, 12u));
    CHECK(holds_exactly(vs_2_0, boolean, 16u));
    CHECK(holds_exactly(vs_2_0, label, 16u));
    CHECK(holds_exactly(vs_2_0, predicate, 0u));
    const D3d9RegisterFile vs_2_x(0xfffe0201u);
    CHECK(holds_exactly(vs_2_x, temp, 32u));
    CHECK(holds_exactly(vs_2_x, predicate, 1u));
    const D3d9RegisterFile vs_3_0(0xfffe0300u);
    CHECK(holds_exactly(vs_3_0, output, 12u));
    CHECK(holds_exactly(vs_3_0, rasterizer, 0u));
    CHECK(holds_exactly(vs_3_0, sampler, 4u));
    CHECK(holds_exactly(vs_3_0, label, 2048u));
    CHECK(holds_exactly(vs_3_0, loop, 1u));
}

TEST(d3d9_register_file, a_pixel_shader_has_the_registers_of_its_model_and_no_more)
{
    const D3d9RegisterFile ps_1_1(0xffff0101u);
    CHECK(holds_exactly(ps_1_1, temp, 2u));
    CHECK(holds_exactly(ps_1_1, constant, 8u));
    CHECK(holds_exactly(ps_1_1, address, 4u));
    CHECK(holds_exactly(ps_1_1, color, 0u));
    const D3d9RegisterFile ps_1_4(0xffff0104u);
    CHECK(holds_exactly(ps_1_4, temp, 6u));
    CHECK(holds_exactly(ps_1_4, address, 6u));
    const D3d9RegisterFile ps_2_0(0xffff0200u);
    CHECK(holds_exactly(ps_2_0, temp, 12u));
    CHECK(holds_exactly(ps_2_0, constant, 32u));
    CHECK(holds_exactly(ps_2_0, address, 8u));
    CHECK(holds_exactly(ps_2_0, sampler, 16u));
    CHECK(holds_exactly(ps_2_0, color, 4u));
    CHECK(holds_exactly(ps_2_0, depth, 1u));
    CHECK(holds_exactly(ps_2_0, integer, 0u));
    const D3d9RegisterFile ps_2_x(0xffff0201u);
    CHECK(holds_exactly(ps_2_x, temp, 32u));
    CHECK(holds_exactly(ps_2_x, integer, 16u));
    CHECK(holds_exactly(ps_2_x, loop, 0u));
    const D3d9RegisterFile ps_3_0(0xffff0300u);
    CHECK(holds_exactly(ps_3_0, input, 10u));
    CHECK(holds_exactly(ps_3_0, constant, 224u));
    CHECK(holds_exactly(ps_3_0, address, 0u));
    CHECK(holds_exactly(ps_3_0, misc, 2u));
    CHECK(holds_exactly(ps_3_0, loop, 1u));
}

TEST(d3d9_register_file, no_model_has_the_upper_constant_banks_or_an_unnamed_type)
{
    for (const std::uint32_t version : {0xfffe0101u, 0xfffe0300u, 0xffff0104u, 0xffff0300u}) {
        const D3d9RegisterFile file(version);
        CHECK(!file.holds(constant_2, 0u));
        CHECK(!file.holds(20u, 0u));
        CHECK(!file.holds(31u, 0u));
        CHECK(!file.holds(32u, 0u));
    }
    const D3d9RegisterFile unknown(0xfffe0400u);
    CHECK(!unknown.holds(temp, 0u));
    CHECK(!D3d9RegisterFile(0xffff0000u).holds(temp, 0u));
}
