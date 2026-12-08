#ifndef AV_D3D9_REGISTER_FILE_HPP
#define AV_D3D9_REGISTER_FILE_HPP

#include <stdint.h>

namespace av {

// The registers one Direct3D 9 shader model has, by register type, as the runtime's validator counts them against
// the caps the host reports: DXVK and dxbc-spirv index fixed tables with a register's number, trusting it is one.
class D3d9RegisterFile {
public:
    static constexpr uint32_t types = 32u;

    explicit D3d9RegisterFile(uint32_t version);

    bool holds(uint32_t type, uint32_t index) const;

private:
    uint16_t counts_[types];
};

}

#endif
