#ifndef AV_READ_WINDOW_HPP
#define AV_READ_WINDOW_HPP

#include <stdint.h>

struct D3D11_BOX;

namespace av {

class MappedRows;
class TexelLayout;

// The part of a subresource a read of bytes [offset, offset + capacity) of its packed rows needs staged: the bytes of
// a buffer, the block rows of a one-slice texture, the slices of a volume. A plane of a planar format spans the
// whole height, so a planar subresource is staged whole.
class ReadWindow {
public:
    ReadWindow(const TexelLayout &layout, bool buffer, uint32_t width, uint32_t height, uint32_t depth, uint64_t offset,
               uint64_t capacity);

    uint64_t total() const;
    uint32_t row_bytes() const;
    uint32_t slice_bytes() const;
    void     box(D3D11_BOX &box) const;
    uint64_t origin(uint64_t row_pitch, uint64_t depth_pitch) const;
    uint64_t copy(const MappedRows &rows, uint8_t *data, uint64_t row_pitch, uint64_t depth_pitch) const;

private:
    uint32_t row_;
    uint32_t rows_;
    uint64_t total_;
    uint64_t offset_;
    uint64_t end_;
    uint32_t left_;
    uint32_t right_;
    uint32_t top_;
    uint32_t bottom_;
    uint32_t front_;
    uint32_t back_;
    uint32_t first_line_;
    uint32_t line_end_;
};

}

#endif
