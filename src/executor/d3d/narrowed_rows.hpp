#ifndef AV_NARROWED_ROWS_HPP
#define AV_NARROWED_ROWS_HPP

#include "executor/d3d/mapped_rows.hpp"

#include <stdint.h>

namespace av {

// The rows of a texture stored with four 32-bit channels, read as the three-channel rows its application knows: an
// offset is into rows of 12-byte texels packed slice after slice, and the fourth channel of every stored texel is
// left out.
class NarrowedRows final : public MappedRows {
public:
    NarrowedRows(uint64_t row_bytes, uint64_t slice_bytes, uint64_t row_pitch, uint64_t depth_pitch);

    void open(const uint8_t *mapping) override;
    void copy(uint8_t *to, uint64_t offset, uint64_t size) const override;

private:
    uint64_t       row_bytes_;
    uint64_t       slice_bytes_;
    uint64_t       row_pitch_;
    uint64_t       depth_pitch_;
    const uint8_t *mapping_;
};

}

#endif
