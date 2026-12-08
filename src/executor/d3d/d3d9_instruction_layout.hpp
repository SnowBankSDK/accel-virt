#ifndef AV_D3D9_INSTRUCTION_LAYOUT_HPP
#define AV_D3D9_INSTRUCTION_LAYOUT_HPP

#include <stdint.h>

namespace av {

// The operands one Direct3D 9 instruction takes in one shader model, as DXVK's parser lays them out (dxbc-spirv
// sm3_parser.cpp, g_instructionLayouts and Instruction::getLayout): a declaration token, a destination, sources,
// then immediate values.
class D3d9InstructionLayout {
public:
    D3d9InstructionLayout(uint32_t version, uint32_t token);

    bool     declares() const;
    bool     writes() const;
    uint32_t sources() const;
    uint32_t immediates() const;
    uint32_t tokens() const;

private:
    uint32_t declares_;
    uint32_t writes_;
    uint32_t sources_;
    uint32_t immediates_;
};

}

#endif
