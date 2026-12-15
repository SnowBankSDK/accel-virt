#ifndef AV_WIDENED_ROWS_HPP
#define AV_WIDENED_ROWS_HPP

#include <stdint.h>

namespace av {

// Rows of three 32-bit channels made rows of four, for a texture the host stores with a fourth channel: a piece of
// at most most_texels texels at a time, each given the word a missing fourth channel reads as.
class WidenedRows {
public:
    static constexpr uint32_t most_texels = 4096u;

    WidenedRows();

    uint32_t       row_bytes(uint32_t width) const;
    const uint8_t *fill(const uint8_t *from, uint64_t row_pitch, uint32_t width, uint32_t rows, uint32_t fourth);

private:
    static constexpr uint32_t stored_texel = 16u;

    uint32_t filled_;
    uint8_t  texels_[most_texels * stored_texel];
};

}

#endif
