#ifndef AV_WIDENED_TEXTURE_HPP
#define AV_WIDENED_TEXTURE_HPP

#include <stdint.h>

struct ID3D11Resource;

namespace av {

// A texture the host stores with a fourth channel its application does not know of (WidenedRgbStorage): the mark
// on it, the format the application was told for the one it is stored with, and the reverse for a view of it.
class WidenedTexture {
public:
    explicit WidenedTexture(ID3D11Resource *texture);

    bool     widen();
    bool     widened() const;
    uint32_t told(uint32_t stored_format) const;
    uint32_t stored(uint32_t told_format) const;
    uint32_t fourth(uint32_t told_format) const;

private:
    ID3D11Resource *texture_;
    bool            widened_;
};

}

#endif
