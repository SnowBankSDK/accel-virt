#ifndef AV_D3D_MAP_READ_ANSWER_HPP
#define AV_D3D_MAP_READ_ANSWER_HPP

#include "icd/d3d/hresult.hpp"

#include <stdint.h>

namespace av::d3d {

// What a Direct3D 10 or 11 map answers when the host answered the read of its subresource. ResourceMap may set only
// E_OUTOFMEMORY, DXGI_DDI_ERR_WASSTILLDRAWING (with D3D10_DDI_MAP_FLAG_DONOTWAIT) and D3DDDIERR_DEVICEREMOVED: a lost
// host device is a removed device, and any answer the host has no business giving means the guest and the host
// disagree, a driver bug, which removes the device as DXGI_ERROR_DRIVER_INTERNAL_ERROR.
class MapReadAnswer {
public:
    static constexpr uint32_t do_not_wait = 0x00100000u;

    explicit MapReadAnswer(uint32_t ddi_flags);

    [[nodiscard]] bool    waits() const;
    [[nodiscard]] Hresult of(Hresult host) const;

private:
    uint32_t flags_;
};

}

#endif
