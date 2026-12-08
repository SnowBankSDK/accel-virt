#include "executor/d3d/d3d9_instruction_layout.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

struct Layout {
    uint8_t declares_;
    uint8_t writes_;
    uint8_t sources_;
    uint8_t immediates_;
};

constexpr Layout none = {0u, 0u, 0u, 0u};
constexpr Layout write_only = {0u, 1u, 0u, 0u};
constexpr Layout read_1 = {0u, 0u, 1u, 0u};
constexpr Layout read_2 = {0u, 0u, 2u, 0u};
constexpr Layout unary = {0u, 1u, 1u, 0u};
constexpr Layout binary = {0u, 1u, 2u, 0u};
constexpr Layout ternary = {0u, 1u, 3u, 0u};
constexpr Layout declaration = {1u, 1u, 0u, 0u};
constexpr Layout boolean_definition = {0u, 1u, 0u, 1u};
constexpr Layout vector_definition = {0u, 1u, 0u, 4u};
constexpr Layout four_sources = {0u, 1u, 4u, 0u};

// DXVK's table in its order: opcodes 0 to 48, then 64 to 96, then phase, comment and end.
constexpr Layout layouts[] = {
    none,       unary,      binary,     binary,     ternary,    binary,      unary,       unary,
    binary,     binary,     binary,     binary,     binary,     binary,      unary,       unary,
    unary,      binary,     ternary,    unary,      binary,     binary,      binary,      binary,
    binary,     read_1,     read_2,     unary,      none,       none,        write_only,  declaration,
    binary,     binary,     ternary,    unary,      unary,      unary,       read_1,      none,
    read_1,     read_2,     none,       none,       none,       read_2,      unary,       boolean_definition,
    vector_definition,
    unary,      write_only, binary,     unary,      unary,      unary,       unary,       unary,
    unary,      unary,      unary,      none,       binary,     unary,       unary,       unary,
    ternary,    vector_definition,      unary,      unary,      unary,       unary,       unary,
    write_only, ternary,    binary,     ternary,    unary,      unary,       four_sources, binary,
    binary,     read_1,
    none,       none,       none,
};
constexpr uint32_t layout_count = sizeof(layouts) / sizeof(layouts[0]);

constexpr uint32_t opcode_mask = 0xffffu;
constexpr uint32_t major_shift = 8u;
constexpr uint32_t byte_mask = 0xffu;
constexpr uint32_t first_special = 0xfffdu;
constexpr uint32_t special_index = 97u;
constexpr uint32_t folded_from = 64u;
constexpr uint32_t folded_onto = 49u;
constexpr uint32_t sincos_opcode = 37u;
constexpr uint32_t texcoord_opcode = 64u;
constexpr uint32_t tex_opcode = 66u;
constexpr uint32_t sincos_constants = 2u;
constexpr uint32_t sincos_constants_until_major = 2u;
constexpr uint32_t sized_from_major = 2u;
constexpr uint32_t tex_minor_with_source = 4u;

}

// getInstructionLayout folds opcode 0xfffd and up onto the entry after BreakP (96), then every index from 64 on onto
// the entry after DefI (48), so the opcodes 49 to 63 the enumeration skips take TexCrd's layouts on; an index past
// the table has no operands. getLayout then adjusts sincos, tex and texcoord by the model, as here.
D3d9InstructionLayout::D3d9InstructionLayout(uint32_t version, uint32_t token)
    : declares_(0u), writes_(0u), sources_(0u), immediates_(0u)
{
    AV_SCOPE("D3d9InstructionLayout::D3d9InstructionLayout");
    const uint32_t opcode = token & opcode_mask;
    const uint32_t major = version >> major_shift & byte_mask;
    const uint32_t minor = version & byte_mask;
    uint32_t       index = opcode >= first_special ? opcode - first_special + special_index : opcode;
    if (index >= folded_from) index = index - folded_from + folded_onto;
    const Layout layout = index < layout_count ? layouts[index] : none;
    declares_ = layout.declares_;
    writes_ = layout.writes_;
    sources_ = layout.sources_;
    immediates_ = layout.immediates_;
    if (opcode == sincos_opcode && major <= sincos_constants_until_major) sources_ += sincos_constants;
    if (opcode == tex_opcode && major < sized_from_major) {
        writes_ = minor <= tex_minor_with_source ? 1u : 0u;
        sources_ = minor == tex_minor_with_source ? 1u : 0u;
    }
    if (opcode == texcoord_opcode && major == 1u && minor < tex_minor_with_source) sources_ = 0u;
}

bool D3d9InstructionLayout::declares() const
{
    AV_SCOPE("D3d9InstructionLayout::declares");
    return declares_ != 0u;
}

bool D3d9InstructionLayout::writes() const
{
    AV_SCOPE("D3d9InstructionLayout::writes");
    return writes_ != 0u;
}

uint32_t D3d9InstructionLayout::sources() const
{
    AV_SCOPE("D3d9InstructionLayout::sources");
    return sources_;
}

uint32_t D3d9InstructionLayout::immediates() const
{
    AV_SCOPE("D3d9InstructionLayout::immediates");
    return immediates_;
}

// Below shader model 2 an instruction carries no length: DXVK reads one token for each declaration, register and
// boolean immediate and four for each vector immediate.
uint32_t D3d9InstructionLayout::tokens() const
{
    AV_SCOPE("D3d9InstructionLayout::tokens");
    return declares_ + writes_ + sources_ + immediates_;
}

}
