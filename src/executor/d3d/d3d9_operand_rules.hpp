#ifndef AV_D3D9_OPERAND_RULES_HPP
#define AV_D3D9_OPERAND_RULES_HPP

#include "executor/d3d/d3d9_register_file.hpp"

#include <stdint.h>

namespace av {

// The register rules of the runtime's shader validator that DXVK and dxbc-spirv take for granted, applied to one
// shader's instructions in order: every register an operand names is in the model's register file, a texture
// instruction names its stage by the kind of register the model gives it, a definition sets a constant of its own
// kind, and a register or semantic is declared once. DXVK indexes fixed tables with register numbers and counts
// declarations into a fixed signature, so a shader past these rules would write past them in QEMU.
class D3d9OperandRules {
public:
    explicit D3d9OperandRules(uint32_t version);
    D3d9OperandRules(const D3d9OperandRules &) = delete;
    D3d9OperandRules &operator=(const D3d9OperandRules &) = delete;

    [[nodiscard]] bool admits(const uint32_t *instruction, uint32_t span);

private:
    static constexpr uint32_t max_sources = 4u;
    static constexpr uint32_t directions = 2u;
    static constexpr uint32_t usages = 16u;

    struct Cursor {
        const uint32_t *tokens_;
        uint32_t        span_;
        uint32_t        at_;
        bool            predicated_;
    };

    bool vertex() const;
    uint32_t major() const;
    bool next_register(Cursor &cursor, bool destination, uint32_t &token) const;
    bool relative_holds(Cursor &cursor, bool destination, uint32_t type) const;
    bool predicate_holds(Cursor &cursor) const;
    bool definition_holds(uint32_t opcode, uint32_t written) const;
    bool stage_holds(uint32_t opcode, uint32_t written, const uint32_t *read) const;
    bool declarable(uint32_t type) const;
    bool declares(uint32_t declaration, uint32_t written);

    uint32_t         version_;
    D3d9RegisterFile file_;
    uint32_t         declared_[D3d9RegisterFile::types];
    uint16_t         semantics_[directions][usages];
};

}

#endif
