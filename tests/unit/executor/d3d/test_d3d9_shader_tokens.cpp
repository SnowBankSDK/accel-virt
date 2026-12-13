#include "executor/d3d/d3d9_shader_tokens.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/wire/wire_arena.hpp"

#include <cstdint>
#include <cstring>

using av::D3d9ShaderTokens;

namespace {

constexpr std::uint32_t end = 0x0000ffffu;
constexpr std::uint32_t vs_2_0 = 0xfffe0200u;
constexpr std::uint32_t vs_3_0 = 0xfffe0300u;
constexpr std::uint32_t ps_2_0 = 0xffff0200u;
constexpr std::uint32_t ps_1_4 = 0xffff0104u;
constexpr std::uint32_t vs_1_1 = 0xfffe0101u;
constexpr std::uint32_t ps_1_1 = 0xffff0101u;
constexpr std::uint32_t mov = 0x02000001u;
constexpr std::uint32_t dst_opos = 0xc00f0000u;
constexpr std::uint32_t src_v0 = 0x90e40000u;
constexpr std::uint32_t comment_2 = 0x0002fffeu;
constexpr std::uint32_t ps_3_0 = 0xffff0300u;
constexpr std::uint32_t dcl = 0x0200001fu;
constexpr std::uint32_t sampler_2d = 0x90000000u;
constexpr std::uint32_t dst_o0 = 0xe00f0000u;

class Scratch {
public:
    Scratch() : arena_(block_, sizeof block_) {}
    av::WireArena *arena() { return &arena_; }

private:
    alignas(16) std::uint8_t block_[4096];
    av::WireArena arena_;
};

bool judged(const std::uint32_t *tokens, std::size_t count, bool &vertex)
{
    std::uint8_t bytes[64 * 4] = {};
    std::memcpy(bytes, tokens, count * 4u);
    Scratch scratch;
    const D3d9ShaderTokens code(scratch.arena(), bytes, count * 4u);
    vertex = code.vertex();
    return code.valid();
}

}

TEST(d3d9_shader_tokens, accepts_a_shader_each_model_writes)
{
    bool vertex = false;
    const std::uint32_t vs2[] = {vs_2_0, mov, dst_opos, src_v0, end};
    CHECK(judged(vs2, 5u, vertex));
    CHECK(vertex);
    const std::uint32_t vs3[] = {vs_3_0, comment_2, 0x41414141u, 0x42424242u, mov, dst_o0, src_v0, end};
    CHECK(judged(vs3, 8u, vertex));
    CHECK(vertex);
    const std::uint32_t ps2[] = {ps_2_0, end};
    CHECK(judged(ps2, 2u, vertex));
    CHECK(!vertex);
    const std::uint32_t ps14[] = {ps_1_4, 0x00000001u, 0x800f0000u, 0xb0e40000u, end};
    CHECK(judged(ps14, 5u, vertex));
    const std::uint32_t vs11[] = {vs_1_1, end};
    CHECK(judged(vs11, 2u, vertex));
    CHECK(vertex);
}

TEST(d3d9_shader_tokens, refuses_what_is_not_a_whole_shader)
{
    bool vertex = false;
    const std::uint32_t unterminated[] = {vs_2_0, mov, dst_opos, src_v0};
    CHECK(!judged(unterminated, 4u, vertex));
    const std::uint32_t early_end[] = {vs_2_0, end, mov, dst_opos, src_v0, end};
    CHECK(!judged(early_end, 6u, vertex));
    const std::uint32_t version_only[] = {vs_2_0};
    CHECK(!judged(version_only, 1u, vertex));
    const std::uint32_t long_instruction[] = {vs_2_0, 0x0f000001u, dst_opos, end};
    CHECK(!judged(long_instruction, 4u, vertex));
    const std::uint32_t long_comment[] = {ps_2_0, 0x0010fffeu, end};
    CHECK(!judged(long_comment, 3u, vertex));
    const std::uint32_t model_4[] = {0xfffe0400u, end};
    CHECK(!judged(model_4, 2u, vertex));
    const std::uint32_t ps_2_2[] = {0xffff0202u, end};
    CHECK(!judged(ps_2_2, 2u, vertex));
    const std::uint32_t untyped[] = {0x00000200u, end};
    CHECK(!judged(untyped, 2u, vertex));
}

TEST(d3d9_shader_tokens, refuses_a_length_that_is_not_whole_dwords)
{
    const std::uint32_t ps2[] = {ps_2_0, end};
    std::uint8_t bytes[12] = {};
    std::memcpy(bytes, ps2, sizeof(ps2));
    Scratch scratch;
    CHECK(!D3d9ShaderTokens(scratch.arena(), bytes, 7u).valid());
    CHECK(!D3d9ShaderTokens(scratch.arena(), bytes, 9u).valid());
    CHECK(!D3d9ShaderTokens(scratch.arena(), bytes, 0u).valid());
    CHECK(!D3d9ShaderTokens(scratch.arena(), nullptr, 8u).valid());
    CHECK(D3d9ShaderTokens(scratch.arena(), bytes, 8u).valid());
    CHECK_EQ(D3d9ShaderTokens(scratch.arena(), bytes, 8u).dwords(), 2u);
}

TEST(d3d9_shader_tokens, survives_every_byte_flipped)
{
    const std::uint32_t vs3[] = {vs_3_0, comment_2, 0x41414141u, 0x42424242u, mov, dst_o0, src_v0, end};
    for (std::size_t at = 0u; at < sizeof(vs3); at++) {
        std::uint8_t bytes[sizeof(vs3)];
        std::memcpy(bytes, vs3, sizeof(vs3));
        bytes[at] = static_cast<std::uint8_t>(bytes[at] ^ 0xffu);
        Scratch scratch;
        const D3d9ShaderTokens code(scratch.arena(), bytes, sizeof(bytes));
        if (code.valid()) CHECK_EQ(code.dwords(), 8u);
    }
}

TEST(d3d9_shader_tokens, a_comment_is_walked_by_its_length_in_every_model)
{
    bool vertex = false;
    const std::uint32_t vs11_comment[] = {vs_1_1, comment_2, 0x41414141u, 0x42424242u, mov, dst_opos, src_v0, end};
    CHECK(judged(vs11_comment, 8u, vertex));
    const std::uint32_t vs11_long_comment[] = {vs_1_1, 0x7ffffffeu, end};
    CHECK(!judged(vs11_long_comment, 3u, vertex));
    const std::uint32_t ps14_long_comment[] = {ps_1_4, 0x0003fffeu, end};
    CHECK(!judged(ps14_long_comment, 3u, vertex));
}

TEST(d3d9_shader_tokens, a_phase_has_no_operands_whatever_its_length_bits_say)
{
    bool vertex = false;
    const std::uint32_t ps2_phase_hides_comment[] = {ps_2_0, 0x0100fffdu, 0x7ffffffeu, end};
    CHECK(!judged(ps2_phase_hides_comment, 4u, vertex));
    const std::uint32_t ps14_phase[] = {ps_1_4, 0x0000fffdu, 0x00000001u, 0x800f0000u, 0xb0e40000u, end};
    CHECK(judged(ps14_phase, 6u, vertex));
    const std::uint32_t ps2_phase_skipping_end[] = {ps_2_0, 0x0100fffdu, end, end};
    CHECK(!judged(ps2_phase_skipping_end, 4u, vertex));
}

TEST(d3d9_shader_tokens, a_model_1_instruction_spans_the_operands_of_its_opcode)
{
    bool vertex = false;
    const std::uint32_t short_mad[] = {vs_1_1, 0x00000004u, dst_opos, src_v0, end};
    CHECK(!judged(short_mad, 5u, vertex));
    const std::uint32_t mad[] = {vs_1_1, 0x00000004u, dst_opos, src_v0, src_v0, src_v0, end};
    CHECK(judged(mad, 7u, vertex));
    const std::uint32_t def_like_a_comment[] = {ps_1_1, 0x00000051u, 0xa00f0000u, 0x3f7ffffeu, 0x0000ffffu, 0u, 0u,
                                                end};
    CHECK(judged(def_like_a_comment, 8u, vertex));
    const std::uint32_t sincos[] = {vs_1_1, 0x00000025u, dst_opos, src_v0, src_v0, src_v0, end};
    CHECK(judged(sincos, 7u, vertex));
    const std::uint32_t unknown_opcode[] = {vs_1_1, 0x00000070u, end};
    CHECK(judged(unknown_opcode, 3u, vertex));
}

TEST(d3d9_shader_tokens, model_1_texture_instructions_take_the_operands_of_their_minor_version)
{
    bool vertex = false;
    const std::uint32_t ps11_tex[] = {ps_1_1, 0x00000042u, 0xb00f0000u, end};
    CHECK(judged(ps11_tex, 4u, vertex));
    const std::uint32_t ps14_texld[] = {ps_1_4, 0x00000042u, 0x800f0000u, 0xb0e40000u, end};
    CHECK(judged(ps14_texld, 5u, vertex));
    const std::uint32_t ps14_short_texld[] = {ps_1_4, 0x00000042u, 0x800f0000u, end};
    CHECK(!judged(ps14_short_texld, 4u, vertex));
    const std::uint32_t ps11_texcoord[] = {ps_1_1, 0x00000040u, 0xb00f0000u, end};
    CHECK(judged(ps11_texcoord, 4u, vertex));
    const std::uint32_t ps14_texcrd[] = {ps_1_4, 0x00000040u, 0x800f0000u, 0xb0e40000u, end};
    CHECK(judged(ps14_texcrd, 5u, vertex));
}

TEST(d3d9_shader_tokens, opcodes_dxvk_folds_onto_its_texture_layouts_span_those_layouts)
{
    bool vertex = false;
    const std::uint32_t folded_texcrd[] = {vs_1_1, 0x00000031u, dst_opos, src_v0, end};
    CHECK(judged(folded_texcrd, 5u, vertex));
    const std::uint32_t short_folded_texcrd[] = {vs_1_1, 0x00000031u, dst_opos, end};
    CHECK(!judged(short_folded_texcrd, 4u, vertex));
    const std::uint32_t folded_texld[] = {vs_1_1, 0x00000033u, dst_opos, src_v0, src_v0, end};
    CHECK(judged(folded_texld, 6u, vertex));
}

TEST(d3d9_shader_tokens, an_end_opcode_with_control_bits_ends_the_walk_there)
{
    bool vertex = false;
    const std::uint32_t early[] = {vs_2_0, 0x0100ffffu, mov, dst_opos, src_v0, end};
    CHECK(!judged(early, 6u, vertex));
    const std::uint32_t model_1_early[] = {vs_1_1, 0x0001ffffu, end};
    CHECK(!judged(model_1_early, 3u, vertex));
}

TEST(d3d9_shader_tokens, the_tokens_handed_on_are_the_copy_that_was_judged_whatever_the_source_becomes)
{
    const std::uint32_t vs2[] = {vs_2_0, mov, dst_opos, src_v0, end};
    std::uint8_t source[sizeof(vs2)];
    std::memcpy(source, vs2, sizeof(vs2));
    Scratch scratch;
    const D3d9ShaderTokens code(scratch.arena(), source, sizeof(source));
    const std::uint32_t long_comment = 0x7ffffffeu;
    std::memcpy(source + 4u, &long_comment, sizeof(long_comment));
    CHECK(code.valid());
    const std::uint32_t *const handed = code.tokens();
    CHECK(handed != nullptr);
    if (handed == nullptr) return;
    CHECK(static_cast<const void *>(handed) != static_cast<const void *>(source));
    for (std::size_t index = 0u; index < 5u; index++) CHECK_EQ(handed[index], vs2[index]);
    for (std::size_t index = 5u; index < 21u; index++) CHECK_EQ(handed[index], end);
}

TEST(d3d9_shader_tokens, a_shader_refused_or_with_no_room_for_its_copy_hands_on_nothing)
{
    const std::uint32_t early_end[] = {vs_2_0, end, mov, dst_opos, src_v0, end};
    Scratch scratch;
    const D3d9ShaderTokens refused(scratch.arena(), reinterpret_cast<const std::uint8_t *>(early_end),
                                   sizeof(early_end));
    CHECK(!refused.valid());
    CHECK(refused.tokens() == nullptr);
    const std::uint32_t vs2[] = {vs_2_0, mov, dst_opos, src_v0, end};
    alignas(16) std::uint8_t tight[16];
    av::WireArena small(tight, sizeof tight);
    const D3d9ShaderTokens roomless(&small, reinterpret_cast<const std::uint8_t *>(vs2), sizeof(vs2));
    CHECK(!roomless.valid());
    CHECK(roomless.tokens() == nullptr);
    const D3d9ShaderTokens no_arena(nullptr, reinterpret_cast<const std::uint8_t *>(vs2), sizeof(vs2));
    CHECK(!no_arena.valid());
    CHECK(no_arena.tokens() == nullptr);
}

TEST(d3d9_shader_tokens, a_sampler_declared_past_the_models_samplers_is_refused)
{
    bool vertex = false;
    const std::uint32_t s2047[] = {ps_3_0, dcl, sampler_2d, 0xa00f0fffu, end};
    CHECK(!judged(s2047, 5u, vertex));
    const std::uint32_t s16[] = {ps_3_0, dcl, sampler_2d, 0xa00f0810u, end};
    CHECK(!judged(s16, 5u, vertex));
    const std::uint32_t s15[] = {ps_3_0, dcl, sampler_2d, 0xa00f080fu, end};
    CHECK(judged(s15, 5u, vertex));
    const std::uint32_t vs_s4[] = {vs_3_0, dcl, sampler_2d, 0xa00f0804u, end};
    CHECK(!judged(vs_s4, 5u, vertex));
    const std::uint32_t vs_s3[] = {vs_3_0, dcl, sampler_2d, 0xa00f0803u, end};
    CHECK(judged(vs_s3, 5u, vertex));
}

TEST(d3d9_shader_tokens, vertex_inputs_are_declared_once_each_so_at_most_sixteen)
{
    std::uint32_t tokens[64] = {vs_3_0};
    std::size_t   count = 1u;
    for (std::uint32_t input = 0u; input < 16u; input++) {
        tokens[count++] = dcl;
        tokens[count++] = 0x80000005u | input << 16u;
        tokens[count++] = 0x900f0000u | input;
    }
    tokens[count] = end;
    bool vertex = false;
    CHECK(judged(tokens, count + 1u, vertex));
    tokens[count++] = dcl;
    tokens[count++] = 0x80000006u;
    tokens[count++] = 0x900f0000u;
    tokens[count] = end;
    CHECK(!judged(tokens, count + 1u, vertex));
    tokens[count - 1u] = 0x900f0010u;
    CHECK(!judged(tokens, count + 1u, vertex));
}

TEST(d3d9_shader_tokens, an_operand_is_judged_inside_the_instruction_that_spans_it)
{
    bool vertex = false;
    const std::uint32_t temp_32[] = {vs_3_0, mov, 0x800f0020u, src_v0, end};
    CHECK(!judged(temp_32, 5u, vertex));
    const std::uint32_t temp_31[] = {vs_3_0, mov, 0x800f001fu, src_v0, end};
    CHECK(judged(temp_31, 5u, vertex));
    const std::uint32_t constant_256[] = {vs_2_0, mov, dst_opos, 0xa0e40100u, end};
    CHECK(!judged(constant_256, 5u, vertex));
    const std::uint32_t longer_than_its_operands[] = {vs_2_0, 0x03000001u, dst_opos, src_v0, src_v0, end};
    CHECK(!judged(longer_than_its_operands, 6u, vertex));
    const std::uint32_t not_a_parameter[] = {vs_2_0, mov, dst_opos, 0x10e40000u, end};
    CHECK(!judged(not_a_parameter, 5u, vertex));
}

TEST(d3d9_shader_tokens, accepts_the_shaders_the_runtime_and_compilers_write)
{
    const std::uint32_t pass_through_vs[] = {vs_2_0,      0x0200001fu, 0x80000000u, 0x900f0000u, 0x0200001fu,
                                             0x8000000au, 0x900f0001u, 0x02000001u, 0xc00f0000u, 0x90e40000u,
                                             0x02000001u, 0xd00f0000u, 0x90e40001u, end};
    const std::uint32_t runtime_texture_ps_t0[] = {
        ps_2_0,      0x0002fffeu, 0x54584554u, 0x00464624u, 0x0200001fu, 0x80000000u, 0x900f0000u, 0x0200001fu,
        0x80000000u, 0xb00f0000u, 0x0200001fu, 0x90000000u, 0xa00f0800u, 0x03000042u, 0x802f0001u, 0xb0e40000u,
        0xa0e40800u, 0x03000005u, 0x80370005u, 0x80e40001u, 0x90e40000u, 0x02000001u, 0x80380005u, 0x80e40001u,
        0x02000001u, 0x802f0001u, 0x80e40005u, 0x02000001u, 0x802f0800u, 0x80e40001u, end};
    const std::uint32_t texcoord_vs[] = {
        vs_2_0,      0x0200001fu, 0x80000000u, 0x900f0000u, 0x0200001fu, 0x8000000au, 0x900f0001u, 0x0200001fu,
        0x80000005u, 0x900f0002u, 0x0200001fu, 0x80010005u, 0x900f0003u, 0x02000001u, 0xc00f0000u, 0x90e40000u,
        0x02000001u, 0xd00f0000u, 0x90e40001u, 0x02000001u, 0xe00f0000u, 0x90e40002u, 0x02000001u, 0xe00f0001u,
        0x90e40003u, end};
    const std::uint32_t relative_vs_1_1[] = {vs_1_1, 0x0000001fu, 0x80000000u, 0x900f0000u, 0x00000001u, 0xb0010000u,
                                             0x90000000u, 0x00000005u, 0xc00f0000u, 0x90e40000u, 0xa0e42003u, end};
    const std::uint32_t relative_vs_3_0[] = {vs_3_0,      0x0200001fu, 0x80000000u, 0xe00f0000u, 0x0200001fu,
                                             0x80000000u, 0x900f0000u, 0x0200002eu, 0xb0010000u, 0x90000000u,
                                             0x03000001u, 0xe00f0000u, 0xa0e42003u, 0xb0000000u, end};
    const std::uint32_t predicated_ps_3_0[] = {ps_3_0,      0x0200001fu, 0x80000000u, 0x900f0000u, 0x0301005eu,
                                               0xb00f1000u, 0x90e40000u, 0x90e40000u, 0x13000001u, 0x800f0800u,
                                               0xbde41000u, 0x90e40000u, end};
    bool vertex = false;
    CHECK(judged(pass_through_vs, sizeof pass_through_vs / 4u, vertex));
    CHECK(judged(runtime_texture_ps_t0, sizeof runtime_texture_ps_t0 / 4u, vertex));
    CHECK(judged(texcoord_vs, sizeof texcoord_vs / 4u, vertex));
    CHECK(judged(relative_vs_1_1, sizeof relative_vs_1_1 / 4u, vertex));
    CHECK(judged(relative_vs_3_0, sizeof relative_vs_3_0 / 4u, vertex));
    CHECK(judged(predicated_ps_3_0, sizeof predicated_ps_3_0 / 4u, vertex));
}

// What Direct3D 9 sent for a fixed-function draw with indexed vertex blending on a device that reports 32 temps.
TEST(d3d9_shader_tokens, the_fixed_function_shader_direct3d_writes_for_indexed_blending_is_valid_with_its_thirteenth_temp)
{
    const std::uint32_t blending[] = {
        0xfffe0200u, 0x0002fffeu, 0x54584554u, 0x00464624u, 0x0200001fu, 0x80000000u, 0x900f0000u, 0x0200001fu,
        0x8000000au, 0x900f0001u, 0x0200001fu, 0x80000001u, 0x900f0002u, 0x0200001fu, 0x80000002u, 0x900f0003u,
        0x02000001u, 0x80010008u, 0xa0ff0000u, 0x02000001u, 0x800f0007u, 0xa0000000u, 0x03000002u, 0x80010008u,
        0x80000008u, 0x91000002u, 0x02000001u, 0x8002000au, 0x90000003u, 0x03000005u, 0x8002000au, 0x8055000au,
        0xa0550001u, 0x03000002u, 0x8002000au, 0x8055000au, 0xa0ff0001u, 0x0200002eu, 0xb0010000u, 0x8055000au,
        0x04000005u, 0x800f0006u, 0x90000000u, 0xa0e42000u, 0xb0000000u, 0x05000004u, 0x800f0006u, 0x90550000u,
        0xa0e42001u, 0xb0000000u, 0x80e40006u, 0x05000004u, 0x800f0006u, 0x90aa0000u, 0xa0e42002u, 0xb0000000u,
        0x80e40006u, 0x04000002u, 0x800f000cu, 0xa0e42003u, 0xb0000000u, 0x80e40006u, 0x03000005u, 0x800f0006u,
        0x8000000cu, 0xa0e40012u, 0x04000004u, 0x800f0006u, 0x8055000cu, 0xa0e40013u, 0x80e40006u, 0x04000004u,
        0x800f0006u, 0x80aa000cu, 0xa0e40014u, 0x80e40006u, 0x03000002u, 0x800f000au, 0xa0e40015u, 0x80e40006u,
        0x03000005u, 0x800f0006u, 0x8000000au, 0xa0e4001au, 0x04000004u, 0x800f0006u, 0x8055000au, 0xa0e4001bu,
        0x80e40006u, 0x04000004u, 0x800f0006u, 0x80aa000au, 0xa0e4001cu, 0x80e40006u, 0x03000002u, 0x800f0009u,
        0xa0e4001du, 0x80e40006u, 0x04000004u, 0x800f0007u, 0x80e40009u, 0x90000002u, 0x80e40007u, 0x02000001u,
        0x8002000au, 0x90550003u, 0x03000005u, 0x8002000au, 0x8055000au, 0xa0550001u, 0x03000002u, 0x8002000au,
        0x8055000au, 0xa0ff0001u, 0x0200002eu, 0xb0010000u, 0x8055000au, 0x04000005u, 0x800f0006u, 0x90000000u,
        0xa0e42000u, 0xb0000000u, 0x05000004u, 0x800f0006u, 0x90550000u, 0xa0e42001u, 0xb0000000u, 0x80e40006u,
        0x05000004u, 0x800f0006u, 0x90aa0000u, 0xa0e42002u, 0xb0000000u, 0x80e40006u, 0x04000002u, 0x800f000cu,
        0xa0e42003u, 0xb0000000u, 0x80e40006u, 0x03000005u, 0x800f0006u, 0x8000000cu, 0xa0e40012u, 0x04000004u,
        0x800f0006u, 0x8055000cu, 0xa0e40013u, 0x80e40006u, 0x04000004u, 0x800f0006u, 0x80aa000cu, 0xa0e40014u,
        0x80e40006u, 0x03000002u, 0x800f000au, 0xa0e40015u, 0x80e40006u, 0x03000005u, 0x800f0006u, 0x8000000au,
        0xa0e4001au, 0x04000004u, 0x800f0006u, 0x8055000au, 0xa0e4001bu, 0x80e40006u, 0x04000004u, 0x800f0006u,
        0x80aa000au, 0xa0e4001cu, 0x80e40006u, 0x03000002u, 0x800f0009u, 0xa0e4001du, 0x80e40006u, 0x04000004u,
        0xc00f0000u, 0x80e40009u, 0x80000008u, 0x80e40007u, 0x02000001u, 0xd00f0000u, 0x90e40001u, 0x02000001u,
        0xe0010000u, 0xa0e40000u, 0x0000ffffu,
    };
    Scratch scratch;
    const D3d9ShaderTokens code(scratch.arena(), reinterpret_cast<const std::uint8_t *>(blending), sizeof blending);
    CHECK(code.valid());
    CHECK(code.vertex());
    bool vertex = false;
    const std::uint32_t temp_32[] = {0xfffe0200u, 0x02000001u, 0x800f0020u, 0x90e40000u, 0x0000ffffu};
    CHECK(!judged(temp_32, 5u, vertex));
}
