#ifndef AV_WIDENED_RGB_STORAGE_HPP
#define AV_WIDENED_RGB_STORAGE_HPP

#include <stdint.h>

struct ID3D11Device;

namespace av {

// Windows makes mipped textures and texture arrays of every format an adapter has textures of, and a host may have
// the 96-bit R32G32B32 formats for single-level images only (an NVIDIA GPU has the integer ones so). Such a host
// stores a texture of one with a fourth channel, as R32G32B32A32: the three channels are the same words, and the
// bytes an application writes and reads are widened and narrowed on the way.
class WidenedRgbStorage {
public:
    WidenedRgbStorage();

    void     measure(ID3D11Device &device);
    uint32_t stored(uint32_t format) const;
    uint32_t support(uint32_t format, uint32_t host) const;

private:
    static constexpr uint32_t kinds = 3u;

    bool     widened_[kinds];
    uint32_t wide_support_[kinds];
};

}

#endif
