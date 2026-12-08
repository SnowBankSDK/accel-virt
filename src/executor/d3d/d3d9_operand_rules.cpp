#include "executor/d3d/d3d9_operand_rules.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/d3d/d3d9_instruction_layout.hpp"
#include "executor/d3d/d3d9_register_token.hpp"

namespace av {

namespace {

constexpr uint32_t opcode_mask = 0xffffu;
constexpr uint32_t comment_opcode = 0xfffeu;
constexpr uint32_t phase_opcode = 0xfffdu;
constexpr uint32_t defb_opcode = 47u;
constexpr uint32_t defi_opcode = 48u;
constexpr uint32_t first_texture_opcode = 64u;
constexpr uint32_t last_texture_opcode = 95u;
constexpr uint32_t type_shift = 16u;
constexpr uint32_t vertex_type = 0xfffeu;
constexpr uint32_t major_shift = 8u;
constexpr uint32_t byte_mask = 0xffu;
constexpr uint32_t multiple_texture_minor = 4u;
constexpr uint32_t predicated_bit = 28u;
constexpr uint32_t not_modifier = 0xdu;
constexpr uint32_t usage_mask = 0xfu;
constexpr uint32_t usage_index_shift = 16u;
constexpr uint32_t usage_index_mask = 0xfu;
constexpr uint32_t declared_bits = 32u;
constexpr uint32_t position_usage = 0u;
constexpr uint32_t position_register = 0u;
constexpr uint32_t semantic_models_from = 3u;

enum RegisterType : uint32_t {
    temp_register = 0u, input_register = 1u, constant_register = 2u, address_register = 3u, texture_register = 3u,
    output_register = 6u, integer_register = 7u, sampler_register = 10u, boolean_register = 14u, loop_register = 15u,
    misc_register = 17u, predicate_register = 19u,
};

// How a texture instruction of each model names the stage it reads: by a destination t register, whose number DXVK
// takes as the sampler and texture coordinate set, and which is the last of the two or three rows a matrix
// instruction reads (texm3x2tex and texm3x2depth read t(m-1) and t(m), the texm3x3 family t(m-2) to t(m)); by a
// destination r register (ps_1_4's texld); or by its second source, a sampler register. An instruction the model
// does not have is refused, since DXVK would take a sampler number from whatever register it names.
enum Stage : uint8_t { any, refused, by_sampler, by_temp, by_texture, by_texture_2_rows, by_texture_3_rows };
enum StageModel : uint32_t { vertex_models, pixel_1, pixel_1_4, pixel_2_up, stage_models };

constexpr Stage stages[last_texture_opcode - first_texture_opcode + 1u][stage_models] = {
    {refused, by_texture, any, refused},                      // 64 texcoord, texcrd
    {refused, by_texture, any, any},                          // 65 texkill
    {refused, by_texture, by_temp, by_sampler},               // 66 tex, texld
    {refused, by_texture, refused, refused},                  // 67 texbem
    {refused, by_texture, refused, refused},                  // 68 texbeml
    {refused, by_texture, refused, refused},                  // 69 texreg2ar
    {refused, by_texture, refused, refused},                  // 70 texreg2gb
    {refused, by_texture, refused, refused},                  // 71 texm3x2pad
    {refused, by_texture_2_rows, refused, refused},           // 72 texm3x2tex
    {refused, by_texture, refused, refused},                  // 73 texm3x3pad
    {refused, by_texture_3_rows, refused, refused},           // 74 texm3x3tex
    {any, any, any, any},                                     // 75
    {refused, by_texture_3_rows, refused, refused},           // 76 texm3x3spec
    {refused, by_texture_3_rows, refused, refused},           // 77 texm3x3vspec
    {any, any, any, any},                                     // 78 expp
    {any, any, any, any},                                     // 79 logp
    {any, any, any, any},                                     // 80 cnd
    {any, any, any, any},                                     // 81 def
    {refused, by_texture, refused, refused},                  // 82 texreg2rgb
    {refused, by_texture, refused, refused},                  // 83 texdp3tex
    {refused, by_texture_2_rows, refused, refused},           // 84 texm3x2depth
    {refused, by_texture, refused, refused},                  // 85 texdp3
    {refused, by_texture_3_rows, refused, refused},           // 86 texm3x3
    {refused, refused, any, refused},                         // 87 texdepth
    {any, any, any, any},                                     // 88 cmp
    {refused, refused, any, refused},                         // 89 bem
    {any, any, any, any},                                     // 90 dp2add
    {any, any, any, any},                                     // 91 dsx
    {any, any, any, any},                                     // 92 dsy
    {refused, refused, refused, by_sampler},                  // 93 texldd
    {any, any, any, any},                                     // 94 setp
    {by_sampler, refused, refused, by_sampler},               // 95 texldl
};

}

D3d9OperandRules::D3d9OperandRules(uint32_t version) : version_(version), file_(version), declared_{}, semantics_{}
{
    AV_SCOPE("D3d9OperandRules::D3d9OperandRules");
}

bool D3d9OperandRules::vertex() const
{
    AV_SCOPE("D3d9OperandRules::vertex");
    return version_ >> type_shift == vertex_type;
}

uint32_t D3d9OperandRules::major() const
{
    AV_SCOPE("D3d9OperandRules::major");
    return version_ >> major_shift & byte_mask;
}

// The operands are decoded as DXVK's parser decodes them (sm3_parser.cpp, Operand::Operand): a register token, a
// relative address token where the model writes one, then after the destination the predicate token of a
// predicated instruction. Every token of the instruction's span is one of its operands.
bool D3d9OperandRules::admits(const uint32_t *instruction, uint32_t span)
{
    AV_SCOPE("D3d9OperandRules::admits");
    const uint32_t opcode = instruction[0] & opcode_mask;
    if (opcode == comment_opcode || opcode == phase_opcode) return true;
    const D3d9InstructionLayout layout(version_, instruction[0]);
    const bool                  predicated = (instruction[0] >> predicated_bit & 1u) != 0u;
    Cursor                      cursor = {instruction + 1u, span, layout.declares() ? 1u : 0u, predicated};
    uint32_t                    written = 0u;
    uint32_t                    read[max_sources] = {};
    if (cursor.at_ > span || layout.sources() > max_sources) return false;
    if (layout.writes() && !next_register(cursor, true, written)) return false;
    for (uint32_t index = 0u; index < layout.sources(); index++)
        if (!next_register(cursor, false, read[index])) return false;
    if (layout.immediates() != span - cursor.at_) return false;
    if (layout.declares()) return declares(instruction[1], written);
    if (layout.immediates() != 0u) return definition_holds(opcode, written);
    return stage_holds(opcode, written, read);
}

bool D3d9OperandRules::next_register(Cursor &cursor, bool destination, uint32_t &token) const
{
    AV_SCOPE("D3d9OperandRules::next_register");
    if (cursor.at_ >= cursor.span_) return false;
    token = cursor.tokens_[cursor.at_++];
    const D3d9RegisterToken named(token);
    if (!named.parameter() || !file_.holds(named.type(), named.index())) return false;
    if (named.relative() && !relative_holds(cursor, destination, named.type())) return false;
    return !destination || !cursor.predicated_ || predicate_holds(cursor);
}

// Only constants, inputs and outputs are addressed relatively. Below the models that write the address register
// out, DXVK takes a0 for it, which only vertex shaders have; a written one must be a0 or aL, unaddressed itself.
bool D3d9OperandRules::relative_holds(Cursor &cursor, bool destination, uint32_t type) const
{
    AV_SCOPE("D3d9OperandRules::relative_holds");
    constexpr uint32_t written_source_from = 2u, written_destination_from = 3u;
    if (type != constant_register && type != input_register && type != output_register) return false;
    if (major() < (destination ? written_destination_from : written_source_from)) return vertex();
    if (cursor.at_ >= cursor.span_) return false;
    const D3d9RegisterToken address(cursor.tokens_[cursor.at_++]);
    const uint32_t          by = address.type();
    const bool known = (by == address_register && vertex()) || (by == loop_register && file_.holds(by, 0u));
    return known && address.parameter() && address.index() == 0u && !address.relative();
}

bool D3d9OperandRules::predicate_holds(Cursor &cursor) const
{
    AV_SCOPE("D3d9OperandRules::predicate_holds");
    if (cursor.at_ >= cursor.span_) return false;
    const D3d9RegisterToken predicate(cursor.tokens_[cursor.at_++]);
    return predicate.parameter() && predicate.type() == predicate_register && predicate.index() == 0u &&
           file_.holds(predicate_register, 0u) && (predicate.modifier() == 0u || predicate.modifier() == not_modifier);
}

// DXVK reads one immediate for a boolean constant and four for any other, by the register the definition writes.
bool D3d9OperandRules::definition_holds(uint32_t opcode, uint32_t written) const
{
    AV_SCOPE("D3d9OperandRules::definition_holds");
    const uint32_t type = D3d9RegisterToken(written).type();
    if (opcode == defb_opcode) return type == boolean_register;
    if (opcode == defi_opcode) return type == integer_register;
    return type == constant_register;
}

bool D3d9OperandRules::stage_holds(uint32_t opcode, uint32_t written, const uint32_t *read) const
{
    AV_SCOPE("D3d9OperandRules::stage_holds");
    if (opcode < first_texture_opcode || opcode > last_texture_opcode) return true;
    StageModel model = pixel_2_up;
    if (vertex()) model = vertex_models;
    else if (major() == 1u) model = (version_ & byte_mask) < multiple_texture_minor ? pixel_1 : pixel_1_4;
    const Stage             stage = stages[opcode - first_texture_opcode][model];
    const D3d9RegisterToken target(written);
    const uint32_t          rows = stage == by_texture_3_rows ? 3u : stage == by_texture_2_rows ? 2u : 1u;
    if (stage == any) return true;
    if (stage == refused) return false;
    if (stage == by_sampler) return D3d9RegisterToken(read[1]).type() == sampler_register;
    if (stage == by_temp) return target.type() == temp_register;
    return target.type() == texture_register && target.index() + 1u >= rows;
}

bool D3d9OperandRules::declarable(uint32_t type) const
{
    AV_SCOPE("D3d9OperandRules::declarable");
    constexpr uint32_t declaring_outputs = 3u, declaring_pixel = 2u;
    if (vertex())
        return type == input_register ||
               (major() == declaring_outputs && (type == output_register || type == sampler_register));
    if (major() < declaring_pixel) return false;
    if (type == input_register || type == sampler_register) return true;
    return major() == declaring_pixel ? type == texture_register : type == misc_register;
}

// dxbc-spirv asserts that no register, and no semantic of inputs or of outputs, is declared twice, and DXVK counts
// each vertex input declaration into a signature of 31 entries. vPos stands for the position semantic of inputs.
bool D3d9OperandRules::declares(uint32_t declaration, uint32_t written)
{
    AV_SCOPE("D3d9OperandRules::declares");
    const D3d9RegisterToken declared(written);
    const uint32_t          type = declared.type();
    const uint32_t          index = declared.index();
    if (!declarable(type) || index >= declared_bits || (declared_[type] >> index & 1u) != 0u) return false;
    const bool semantic =
        (type == input_register || type == output_register) && (vertex() || major() >= semantic_models_from);
    const bool     position = type == misc_register && index == position_register;
    const uint32_t direction = type == output_register ? 1u : 0u;
    const uint32_t usage = position ? position_usage : declaration & usage_mask;
    const uint32_t usage_index = position ? 0u : declaration >> usage_index_shift & usage_index_mask;
    uint16_t      &meanings = semantics_[direction][usage];
    if ((semantic || position) && (meanings >> usage_index & 1u) != 0u) return false;
    if (semantic || position) meanings = static_cast<uint16_t>(meanings | 1u << usage_index);
    declared_[type] |= 1u << index;
    return true;
}

}
