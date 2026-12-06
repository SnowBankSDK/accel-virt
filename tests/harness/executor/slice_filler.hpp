#ifndef AV_SLICE_FILLER_HPP
#define AV_SLICE_FILLER_HPP

#include "executor/shim/d3d_headers.hpp"

#include <cstdint>

namespace av {

class D3d11HostDevice;

class SliceFiller {
public:
    SliceFiller(D3d11HostDevice &device, std::uint32_t slice_bytes, std::uint32_t most_slices);
    ~SliceFiller();
    SliceFiller(const SliceFiller &) = delete;
    SliceFiller &operator=(const SliceFiller &) = delete;

    bool fill();
    void settle();

private:
    D3d11HostDevice     &device_;
    std::uint32_t        most_slices_;
    ID3D11DeviceContext *deferred_;
    ID3D11Buffer        *buffer_;
};

}

#endif
