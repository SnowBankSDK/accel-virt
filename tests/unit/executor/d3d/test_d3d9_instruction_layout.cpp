#include "executor/d3d/d3d9_instruction_layout.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::D3d9InstructionLayout;

namespace {

constexpr std::uint32_t vs_1_1 = 0xfffe0101u, vs_2_0 = 0xfffe0200u, vs_3_0 = 0xfffe0300u;
constexpr std::uint32_t ps_1_1 = 0xffff0101u, ps_1_4 = 0xffff0104u, ps_2_0 = 0xffff0200u;

}

TEST(d3d9_instruction_layout, an_instruction_takes_a_destination_then_its_sources)
{
    const D3d9InstructionLayout mad(vs_1_1, 0x04u);
    CHECK(!mad.declares());
    CHECK(mad.writes());
    CHECK_EQ(mad.sources(), 3u);
    CHECK_EQ(mad.immediates(), 0u);
    CHECK_EQ(mad.tokens(), 4u);
    const D3d9InstructionLayout call(vs_2_0, 0x19u);
    CHECK(!call.writes());
    CHECK_EQ(call.sources(), 1u);
    const D3d9InstructionLayout texldd(ps_2_0, 0x5du);
    CHECK_EQ(texldd.sources(), 4u);
    CHECK_EQ(texldd.tokens(), 5u);
}

TEST(d3d9_instruction_layout, a_declaration_and_a_definition_carry_tokens_that_name_no_register)
{
    const D3d9InstructionLayout dcl(vs_2_0, 0x0200001fu);
    CHECK(dcl.declares());
    CHECK(dcl.writes());
    CHECK_EQ(dcl.sources(), 0u);
    CHECK_EQ(dcl.tokens(), 2u);
    CHECK_EQ(D3d9InstructionLayout(ps_1_1, 0x51u).immediates(), 4u);
    CHECK_EQ(D3d9InstructionLayout(ps_1_1, 0x51u).tokens(), 5u);
    CHECK_EQ(D3d9InstructionLayout(vs_2_0, 0x30u).immediates(), 4u);
    CHECK_EQ(D3d9InstructionLayout(vs_2_0, 0x2fu).immediates(), 1u);
    CHECK_EQ(D3d9InstructionLayout(vs_2_0, 0x2fu).tokens(), 2u);
}

TEST(d3d9_instruction_layout, sincos_and_the_model_1_texture_instructions_follow_the_model)
{
    CHECK_EQ(D3d9InstructionLayout(vs_1_1, 0x25u).sources(), 3u);
    CHECK_EQ(D3d9InstructionLayout(vs_2_0, 0x25u).sources(), 3u);
    CHECK_EQ(D3d9InstructionLayout(vs_3_0, 0x25u).sources(), 1u);
    const D3d9InstructionLayout tex(ps_1_1, 0x42u);
    CHECK(tex.writes());
    CHECK_EQ(tex.sources(), 0u);
    CHECK_EQ(D3d9InstructionLayout(ps_1_4, 0x42u).sources(), 1u);
    CHECK_EQ(D3d9InstructionLayout(ps_2_0, 0x42u).sources(), 2u);
    CHECK(!D3d9InstructionLayout(0xffff0105u, 0x42u).writes());
    CHECK_EQ(D3d9InstructionLayout(ps_1_1, 0x40u).sources(), 0u);
    CHECK_EQ(D3d9InstructionLayout(ps_1_4, 0x40u).sources(), 1u);
}

TEST(d3d9_instruction_layout, opcodes_dxvk_folds_take_the_layouts_they_fold_onto)
{
    const D3d9InstructionLayout skipped(vs_1_1, 0x31u);
    CHECK(skipped.writes());
    CHECK_EQ(skipped.sources(), 1u);
    CHECK_EQ(D3d9InstructionLayout(vs_1_1, 0x33u).sources(), 2u);
    CHECK_EQ(D3d9InstructionLayout(vs_1_1, 0x70u).tokens(), 0u);
    CHECK_EQ(D3d9InstructionLayout(vs_1_1, 0x60u).sources(), 1u);
    CHECK_EQ(D3d9InstructionLayout(vs_1_1, 0x60u).tokens(), 1u);
    CHECK_EQ(D3d9InstructionLayout(vs_1_1, 0xfffdu).tokens(), 0u);
    CHECK_EQ(D3d9InstructionLayout(vs_1_1, 0xffffu).tokens(), 0u);
}
