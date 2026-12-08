#include "executor/d3d/d3d9_register_token.hpp"
#include "harness/framework/test_registry.hpp"

using av::D3d9RegisterToken;

TEST(d3d9_register_token, reads_the_type_from_both_of_its_bit_fields)
{
    const D3d9RegisterToken sampler(0xa00f0fffu);
    CHECK(sampler.parameter());
    CHECK_EQ(sampler.type(), 10u);
    CHECK_EQ(sampler.index(), 2047u);
    CHECK(!sampler.relative());
    CHECK_EQ(D3d9RegisterToken(0x900f0000u).type(), 1u);
    CHECK_EQ(D3d9RegisterToken(0x800f0800u).type(), 8u);
    CHECK_EQ(D3d9RegisterToken(0xb0001000u).type(), 19u);
    CHECK_EQ(D3d9RegisterToken(0xf0001800u).type(), 31u);
    CHECK_EQ(D3d9RegisterToken(0x00000000u).type(), 0u);
}

TEST(d3d9_register_token, reads_the_parameter_relative_and_modifier_bits)
{
    CHECK(!D3d9RegisterToken(0x7fffffffu).parameter());
    CHECK(D3d9RegisterToken(0xa0e42005u).relative());
    CHECK_EQ(D3d9RegisterToken(0xa0e42005u).index(), 5u);
    CHECK_EQ(D3d9RegisterToken(0xbd000000u).modifier(), 0xdu);
    CHECK_EQ(D3d9RegisterToken(0xb0000000u).modifier(), 0u);
}
