#ifndef AV_ICD_D3D9_STATE_SET_TYPE_HPP
#define AV_ICD_D3D9_STATE_SET_TYPE_HPP

#include <stdint.h>

namespace av::d3d {

class D3d9StateEntry;

// The states a state block of one D3DSTATEBLOCKTYPE captures, as DXVK's own CreateStateBlock captures them.
class D3d9StateSetType {
public:
    explicit D3d9StateSetType(uint32_t type);

    bool known() const;
    bool holds(const D3d9StateEntry &entry) const;

private:
    bool pixel(const D3d9StateEntry &entry) const;
    bool vertex(const D3d9StateEntry &entry) const;
    bool listed(const uint8_t *states, uint32_t count, uint32_t state) const;

    uint32_t type_;
};

}

#endif
