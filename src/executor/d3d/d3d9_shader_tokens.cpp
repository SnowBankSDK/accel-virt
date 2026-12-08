#include "executor/d3d/d3d9_shader_tokens.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/wire/wire_arena.hpp"

#include <string.h>

namespace av {

namespace {

constexpr uint32_t end_token = 0x0000ffffu;
constexpr uint32_t end_opcode = 0xffffu;
constexpr uint32_t comment_opcode = 0xfffeu;
constexpr uint32_t phase_opcode = 0xfffdu;
constexpr uint32_t vertex_type = 0xfffeu;
constexpr uint32_t pixel_type = 0xffffu;
constexpr uint32_t type_shift = 16u;
constexpr uint32_t major_shift = 8u;
constexpr uint32_t byte_mask = 0xffu;
constexpr uint32_t opcode_mask = 0xffffu;
constexpr uint32_t comment_length_shift = 16u;
constexpr uint32_t comment_length_mask = 0x7fffu;
constexpr uint32_t length_shift = 24u;
constexpr uint32_t length_mask = 0xfu;
constexpr uint32_t dword_bytes = 4u;
constexpr uint32_t sized_from_major = 2u;
// End tokens after the copy, so a walk that ever parted from DXVK's would read an end before the arena's next bytes.
constexpr uint64_t end_padding = 16u;

// DXVK parses with an unbounded reader (dxbc-spirv sm3_parser.cpp, Instruction and getOperandTokenCount): below
// shader model 2 an instruction carries no length, and the parser reads the operand tokens of a fixed layout per
// opcode, a vector immediate being four. These are those layouts' token counts in the order of its table,
// g_instructionLayouts: opcodes 0 to 48, then 64 to 96, then phase, comment and end.
constexpr uint8_t sm1_layout_tokens[] = {
    0u, 2u, 3u, 3u, 4u, 3u, 2u, 2u, 3u, 3u, 3u, 3u, 3u, 3u, 2u, 2u, 2u, 3u, 4u, 2u, 3u, 3u, 3u, 3u, 3u,
    1u, 2u, 2u, 0u, 0u, 1u, 2u, 3u, 3u, 4u, 2u, 2u, 2u, 1u, 0u, 1u, 2u, 0u, 0u, 0u, 2u, 2u, 2u, 5u,
    2u, 1u, 3u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 0u, 3u, 2u, 2u, 2u, 4u, 5u, 2u, 2u, 2u, 2u, 2u, 1u,
    4u, 3u, 4u, 2u, 2u, 5u, 3u, 3u, 1u, 0u, 0u, 0u,
};
constexpr uint32_t sm1_layouts = sizeof(sm1_layout_tokens);
// getInstructionLayout folds opcode 0xfffd and up onto the table entry after BreakP (96), then every index from
// 64 on onto the entry after DefI (48), so the opcodes 49 to 63 the enumeration skips read TexCrd's layouts on.
constexpr uint32_t folded_phase_index = 97u;
constexpr uint32_t folded_from = 64u;
constexpr uint32_t folded_onto = 49u;
constexpr uint32_t sincos_opcode = 37u;
constexpr uint32_t texcoord_opcode = 64u;
constexpr uint32_t tex_opcode = 66u;
constexpr uint32_t sincos_constants = 2u;
constexpr uint32_t tex_minor_with_source = 4u;

}

// The tokens are judged in the host's own copy, which is what DXVK is handed: a blob still lies in guest memory the
// guest can rewrite between a judgement of it and a later read.
D3d9ShaderTokens::D3d9ShaderTokens(WireArena *arena, const uint8_t *code, uint64_t size)
    : copy_(nullptr), dwords_(size / dword_bytes), valid_(false)
{
    AV_SCOPE("D3d9ShaderTokens::D3d9ShaderTokens");
    if (arena == nullptr || code == nullptr || size % dword_bytes != 0u) return;
    uint32_t *const copy = arena->allocate<uint32_t>(static_cast<size_t>(dwords_ + end_padding));
    if (copy == nullptr) return;
    memcpy(copy, code, static_cast<size_t>(size));
    for (uint64_t index = 0u; index < end_padding; index++) copy[dwords_ + index] = end_token;
    copy_ = copy;
    valid_ = judge();
}

bool D3d9ShaderTokens::valid() const
{
    AV_SCOPE("D3d9ShaderTokens::valid");
    return valid_;
}

bool D3d9ShaderTokens::vertex() const
{
    AV_SCOPE("D3d9ShaderTokens::vertex");
    return valid_ && at(0u) >> type_shift == vertex_type;
}

uint64_t D3d9ShaderTokens::dwords() const
{
    AV_SCOPE("D3d9ShaderTokens::dwords");
    return dwords_;
}

const uint32_t *D3d9ShaderTokens::tokens() const
{
    AV_SCOPE("D3d9ShaderTokens::tokens");
    return valid_ ? copy_ : nullptr;
}

uint32_t D3d9ShaderTokens::at(uint64_t index) const
{
    AV_SCOPE("D3d9ShaderTokens::at");
    return copy_[index];
}

bool D3d9ShaderTokens::judge() const
{
    AV_SCOPE("D3d9ShaderTokens::judge");
    constexpr uint64_t smallest = 2u;
    if (dwords_ < smallest || at(dwords_ - 1u) != end_token || !version_known(at(0u))) return false;
    return walks_to_end();
}

bool D3d9ShaderTokens::version_known(uint32_t version) const
{
    AV_SCOPE("D3d9ShaderTokens::version_known");
    const uint32_t type = version >> type_shift;
    const uint32_t major = version >> major_shift & byte_mask;
    const uint32_t minor = version & byte_mask;
    if (type != vertex_type && type != pixel_type) return false;
    switch (major) {
    case 1u: return type == vertex_type ? minor == 1u : minor >= 1u && minor <= 4u;
    case 2u: return minor <= 1u;
    case 3u: return minor == 0u;
    default: return false;
    }
}

// The walk is DXVK's: it stops at the first end opcode, so that must be the last token, or DXVK reads past it.
bool D3d9ShaderTokens::walks_to_end() const
{
    AV_SCOPE("D3d9ShaderTokens::walks_to_end");
    uint64_t index = 1u;
    while (index < dwords_) {
        const uint32_t token = at(index);
        if ((token & opcode_mask) == end_opcode) return index + 1u == dwords_;
        index += 1u + operand_tokens(token);
    }
    return false;
}

uint32_t D3d9ShaderTokens::operand_tokens(uint32_t token) const
{
    AV_SCOPE("D3d9ShaderTokens::operand_tokens");
    const uint32_t opcode = token & opcode_mask;
    if (opcode == comment_opcode) return token >> comment_length_shift & comment_length_mask;
    if (opcode == phase_opcode) return 0u;
    if ((at(0u) >> major_shift & byte_mask) >= sized_from_major) return token >> length_shift & length_mask;
    return sm1_operand_tokens(opcode);
}

uint32_t D3d9ShaderTokens::sm1_operand_tokens(uint32_t opcode) const
{
    AV_SCOPE("D3d9ShaderTokens::sm1_operand_tokens");
    const uint32_t minor = at(0u) & byte_mask;
    if (opcode == sincos_opcode) return sm1_layout_tokens[opcode] + sincos_constants;
    if (opcode == tex_opcode) return minor < tex_minor_with_source ? 1u : 2u;
    if (opcode == texcoord_opcode && minor < tex_minor_with_source) return 1u;
    uint32_t index = opcode >= phase_opcode ? opcode - phase_opcode + folded_phase_index : opcode;
    if (index >= folded_from) index = index - folded_from + folded_onto;
    return index < sm1_layouts ? sm1_layout_tokens[index] : 0u;
}

}
