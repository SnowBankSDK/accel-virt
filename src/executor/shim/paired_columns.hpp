#ifndef AV_PAIRED_COLUMNS_HPP
#define AV_PAIRED_COLUMNS_HPP

#include <stdint.h>

struct ID3D11Resource;

namespace av {

// The columns of a texture PackedYuvStorage stored at half its width: the guest names a column of the YUY2
// texture it made, and the host's texture holds two of them in each texel.
class PairedColumns {
public:
    explicit PairedColumns(ID3D11Resource *texture);

    [[nodiscard]] bool pair();
    uint32_t           column(uint32_t guest_column) const;

private:
    ID3D11Resource *texture_;
    uint32_t        columns_a_texel_;
};

}

#endif
