#include "executor/d3d/d3d9_operand_rules.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <initializer_list>

using av::D3d9OperandRules;

namespace {

constexpr std::uint32_t vs_1_1 = 0xfffe0101u, vs_2_0 = 0xfffe0200u, vs_2_x = 0xfffe0201u, vs_3_0 = 0xfffe0300u;
constexpr std::uint32_t ps_1_1 = 0xffff0101u, ps_1_4 = 0xffff0104u, ps_2_0 = 0xffff0200u, ps_3_0 = 0xffff0300u;
constexpr std::uint32_t r0 = 0x800f0000u, r1 = 0x800f0001u, v0 = 0x900f0000u, v1 = 0x900f0001u, c0 = 0xa00f0000u;
constexpr std::uint32_t t0 = 0xb00f0000u, t1 = 0xb00f0001u, t2 = 0xb00f0002u, s0 = 0xa00f0800u, o0 = 0xe00f0000u;
constexpr std::uint32_t o1 = 0xe00f0001u, b0 = 0xe00f0800u, i0 = 0xf00f0000u, opos = 0xc00f0000u;
constexpr std::uint32_t v_pos = 0x900f1000u, p0 = 0xb00f1000u, a0 = 0xb0000000u, loop_counter = 0xf0e40800u;

std::uint32_t sized(std::uint32_t opcode, std::uint32_t operands) { return opcode | operands << 24u; }

bool admitted(D3d9OperandRules &rules, std::initializer_list<std::uint32_t> instruction)
{
    std::uint32_t tokens[16] = {};
    std::uint32_t count = 0u;
    for (const std::uint32_t token : instruction) tokens[count++] = token;
    return rules.admits(tokens, count - 1u);
}

bool admitted(std::uint32_t version, std::initializer_list<std::uint32_t> instruction)
{
    D3d9OperandRules rules(version);
    return admitted(rules, instruction);
}

}

TEST(d3d9_operand_rules, every_register_an_operand_names_is_in_the_models_register_file)
{
    CHECK(admitted(ps_2_0, {sized(0x01u, 2u), 0x800f000bu, v0}));
    CHECK(admitted(ps_2_0, {sized(0x01u, 2u), 0x800f001fu, v0}));
    CHECK(!admitted(ps_2_0, {sized(0x01u, 2u), 0x800f0020u, v0}));
    CHECK(!admitted(ps_2_0, {sized(0x01u, 2u), r0, 0x900f0002u}));
    CHECK(admitted(vs_2_0, {sized(0x01u, 2u), opos, v0}));
    CHECK(!admitted(vs_3_0, {sized(0x01u, 2u), opos, v0}));
    CHECK(admitted(vs_3_0, {sized(0x01u, 2u), o0, v0}));
    CHECK(!admitted(ps_3_0, {sized(0x01u, 2u), r0, 0xa00f00e0u}));
    CHECK(!admitted(ps_2_0, {sized(0x01u, 2u), r0, 0xa00f1000u}));
}

TEST(d3d9_operand_rules, the_operands_fill_the_instruction_exactly)
{
    CHECK(!admitted(ps_2_0, {sized(0x01u, 1u), r0}));
    CHECK(!admitted(ps_2_0, {sized(0x01u, 3u), r0, v0, v0}));
    CHECK(!admitted(ps_2_0, {sized(0x01u, 2u), r0, 0x100f0000u}));
    CHECK(!admitted(ps_2_0, {sized(0x1fu, 0u)}));
    CHECK(admitted(ps_2_0, {0x0002fffeu, 0x12345678u, 0x9abcdef0u}));
    CHECK(admitted(ps_1_4, {0x0000fffdu}));
}

TEST(d3d9_operand_rules, a_texture_instruction_names_its_stage_by_the_register_its_model_gives_it)
{
    CHECK(admitted(ps_2_0, {sized(0x42u, 3u), r0, t0, s0}));
    CHECK(!admitted(ps_2_0, {sized(0x42u, 3u), r0, t0, c0}));
    CHECK(!admitted(ps_2_0, {sized(0x42u, 3u), r0, t0, 0xa00f0810u}));
    CHECK(!admitted(ps_2_0, {sized(0x43u, 2u), t0, r0}));
    CHECK(admitted(ps_1_1, {0x42u, t0}));
    CHECK(!admitted(ps_1_1, {0x42u, r0}));
    CHECK(admitted(ps_1_4, {0x42u, r0, t0}));
    CHECK(!admitted(ps_1_4, {0x42u, t1, t0}));
    CHECK(!admitted(ps_1_4, {0x43u, t1, t0}));
    CHECK(admitted(vs_3_0, {sized(0x5fu, 3u), r0, v0, s0}));
    CHECK(!admitted(vs_3_0, {sized(0x42u, 3u), r0, v0, s0}));
    CHECK(!admitted(vs_2_0, {sized(0x5fu, 3u), r0, v0, s0}));
    CHECK(!admitted(vs_1_1, {0x42u, r0}));
}

TEST(d3d9_operand_rules, a_matrix_texture_instruction_has_the_rows_before_its_register)
{
    CHECK(!admitted(ps_1_1, {0x4au, t1, t0}));
    CHECK(admitted(ps_1_1, {0x4au, t2, t0}));
    CHECK(!admitted(ps_1_1, {0x48u, t0, t0}));
    CHECK(admitted(ps_1_1, {0x48u, t1, t0}));
    CHECK(!admitted(ps_1_1, {0x56u, t1, t0}));
    CHECK(admitted(ps_1_1, {0x47u, t0, t0}));
}

TEST(d3d9_operand_rules, a_definition_sets_a_constant_of_its_own_kind)
{
    CHECK(admitted(ps_2_0, {sized(0x51u, 5u), c0, 1u, 2u, 3u, 4u}));
    CHECK(!admitted(ps_2_0, {sized(0x51u, 5u), r0, 1u, 2u, 3u, 4u}));
    CHECK(admitted(vs_2_0, {sized(0x2fu, 2u), b0, 1u}));
    CHECK(!admitted(vs_2_0, {sized(0x2fu, 2u), c0, 1u}));
    CHECK(!admitted(vs_2_0, {sized(0x2fu, 5u), b0, 1u, 2u, 3u, 4u}));
    CHECK(admitted(vs_2_0, {sized(0x30u, 5u), i0, 1u, 2u, 3u, 4u}));
    CHECK(!admitted(vs_2_0, {sized(0x30u, 5u), b0, 1u, 2u, 3u, 4u}));
}

TEST(d3d9_operand_rules, a_register_is_declared_once_and_only_where_its_model_declares_it)
{
    D3d9OperandRules ps2(ps_2_0);
    CHECK(admitted(ps2, {sized(0x1fu, 2u), 0x80000000u, v0}));
    CHECK(!admitted(ps2, {sized(0x1fu, 2u), 0x80000000u, v0}));
    CHECK(admitted(ps2, {sized(0x1fu, 2u), 0x80000000u, v1}));
    CHECK(admitted(ps2, {sized(0x1fu, 2u), 0x80000000u, t0}));
    CHECK(admitted(ps2, {sized(0x1fu, 2u), 0x90000000u, s0}));
    CHECK(!admitted(ps2, {sized(0x1fu, 2u), 0x90000000u, s0}));
    CHECK(!admitted(ps2, {sized(0x1fu, 2u), 0x80000000u, r0}));
    CHECK(!admitted(ps_1_4, {0x1fu, 0x80000000u, t0}));
    CHECK(!admitted(vs_2_0, {sized(0x1fu, 2u), 0x80000000u, o0}));
    CHECK(!admitted(ps_3_0, {sized(0x1fu, 2u), 0x80000000u, t0}));
    CHECK(admitted(vs_1_1, {0x1fu, 0x80000000u, v0}));
}

TEST(d3d9_operand_rules, a_semantic_is_declared_once_for_inputs_and_once_for_outputs)
{
    D3d9OperandRules vs3(vs_3_0);
    CHECK(admitted(vs3, {sized(0x1fu, 2u), 0x80000005u, o0}));
    CHECK(!admitted(vs3, {sized(0x1fu, 2u), 0x80000005u, o1}));
    CHECK(admitted(vs3, {sized(0x1fu, 2u), 0x80010005u, o1}));
    CHECK(admitted(vs3, {sized(0x1fu, 2u), 0x80000005u, v0}));
    CHECK(!admitted(vs3, {sized(0x1fu, 2u), 0x80000005u, v1}));
    D3d9OperandRules ps3(ps_3_0);
    CHECK(admitted(ps3, {sized(0x1fu, 2u), 0x80000000u, v_pos}));
    CHECK(!admitted(ps3, {sized(0x1fu, 2u), 0x80000000u, v0}));
    CHECK(admitted(ps3, {sized(0x1fu, 2u), 0x8000000au, v0}));
    D3d9OperandRules ps2(ps_2_0);
    CHECK(admitted(ps2, {sized(0x1fu, 2u), 0x80000000u, v0}));
    CHECK(admitted(ps2, {sized(0x1fu, 2u), 0x80000000u, v1}));
}

TEST(d3d9_operand_rules, relative_addressing_names_an_address_register_the_model_has)
{
    CHECK(admitted(vs_1_1, {0x01u, r0, 0xa0e42000u}));
    CHECK(!admitted(ps_1_4, {0x01u, r0, 0xa0e42000u}));
    CHECK(!admitted(vs_1_1, {0x01u, r0, 0x80e42000u}));
    CHECK(admitted(vs_2_0, {sized(0x01u, 3u), r0, 0xa0e42000u, a0}));
    CHECK(admitted(vs_2_0, {sized(0x01u, 3u), r0, 0xa0e42000u, loop_counter}));
    CHECK(!admitted(vs_2_0, {sized(0x01u, 3u), r0, 0xa0e42000u, a0 | 1u}));
    CHECK(!admitted(vs_2_0, {sized(0x01u, 3u), r0, 0xa0e42000u, a0 | 0x2000u}));
    CHECK(!admitted(vs_2_0, {sized(0x01u, 3u), r0, 0xa0e42000u, a0 & 0x7fffffffu}));
    CHECK(!admitted(vs_2_0, {sized(0x01u, 3u), r0, 0xa0e42000u, r1}));
    CHECK(!admitted(vs_2_0, {sized(0x01u, 2u), r0, 0xa0e42000u}));
    CHECK(admitted(ps_3_0, {sized(0x01u, 3u), r0, 0x90e42000u, loop_counter}));
    CHECK(!admitted(ps_3_0, {sized(0x01u, 3u), r0, 0x90e42000u, a0}));
    CHECK(!admitted(ps_2_0, {sized(0x01u, 3u), r0, 0xa0e42000u, loop_counter}));
    CHECK(admitted(vs_3_0, {sized(0x01u, 3u), 0xe00f2000u, loop_counter, v0}));
    CHECK(!admitted(vs_2_0, {sized(0x01u, 3u), 0xe00f2000u, loop_counter, v0}));
}

TEST(d3d9_operand_rules, a_predicated_instruction_reads_a_predicate_its_model_has)
{
    CHECK(admitted(vs_2_x, {sized(0x10000001u, 3u), r0, p0, v0}));
    CHECK(admitted(vs_2_x, {sized(0x10000001u, 3u), r0, p0 | 0x0d000000u, v0}));
    CHECK(!admitted(vs_2_x, {sized(0x10000001u, 3u), r0, p0 | 0x01000000u, v0}));
    CHECK(!admitted(vs_2_x, {sized(0x10000001u, 3u), r0, p0 | 1u, v0}));
    CHECK(!admitted(vs_2_x, {sized(0x10000001u, 3u), r0, r1, v0}));
    CHECK(!admitted(vs_2_x, {sized(0x10000001u, 3u), r0, p0 & 0x7fffffffu, v0}));
    CHECK(!admitted(vs_2_0, {sized(0x10000001u, 3u), r0, p0, v0}));
    CHECK(!admitted(vs_2_x, {sized(0x10000001u, 1u), r0}));
}
