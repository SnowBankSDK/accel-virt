#ifndef AV_D3D9_SHADER_TOKENS_HPP
#define AV_D3D9_SHADER_TOKENS_HPP

#include <stdint.h>

namespace av {

class WireArena;

class D3d9ShaderTokens {
public:
    D3d9ShaderTokens(WireArena *arena, const uint8_t *code, uint64_t size);

    bool            valid() const;
    bool            vertex() const;
    uint64_t        dwords() const;
    const uint32_t *tokens() const;

private:
    uint32_t at(uint64_t index) const;
    bool     judge() const;
    bool     version_known(uint32_t version) const;
    bool     walks_to_end() const;
    uint32_t operand_tokens(uint32_t token) const;
    uint32_t sm1_operand_tokens(uint32_t opcode) const;

    const uint32_t *copy_;
    uint64_t        dwords_;
    bool            valid_;
};

}

#endif
