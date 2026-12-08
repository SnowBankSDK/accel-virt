#include "executor/d3d/d3d9_shader_tokens.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/d3d/d3d9_instruction_layout.hpp"
#include "executor/d3d/d3d9_operand_rules.hpp"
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
    D3d9OperandRules rules(at(0u));
    return walks_to_end(rules);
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

// The walk is DXVK's: it stops at the first end opcode, so that must be the last token, or DXVK reads past it. Each
// instruction's operands lie before that end and keep the rules of the model, which DXVK assumes and never checks.
bool D3d9ShaderTokens::walks_to_end(D3d9OperandRules &rules) const
{
    AV_SCOPE("D3d9ShaderTokens::walks_to_end");
    uint64_t index = 1u;
    while (index < dwords_) {
        const uint32_t token = at(index);
        if ((token & opcode_mask) == end_opcode) return index + 1u == dwords_;
        const uint32_t span = operand_tokens(token);
        if (span >= dwords_ - index - 1u || !rules.admits(copy_ + index, span)) return false;
        index += 1u + span;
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
    return D3d9InstructionLayout(at(0u), token).tokens();
}

}
