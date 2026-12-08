#ifndef AV_D3D9_REGISTER_TOKEN_HPP
#define AV_D3D9_REGISTER_TOKEN_HPP

#include <stdint.h>

namespace av {

// One Direct3D 9 parameter token: the register it names and how, as DXVK's parser reads it (dxbc-spirv
// sm3_parser.h, Operand).
class D3d9RegisterToken {
public:
    explicit D3d9RegisterToken(uint32_t token);

    bool     parameter() const;
    uint32_t type() const;
    uint32_t index() const;
    bool     relative() const;
    uint32_t modifier() const;

private:
    uint32_t token_;
};

}

#endif
