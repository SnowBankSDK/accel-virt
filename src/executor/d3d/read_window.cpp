#include "executor/d3d/read_window.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/d3d/mapped_rows.hpp"
#include "proto/resources/texel_layout.hpp"

#include "executor/shim/d3d_headers.hpp"

namespace av {

ReadWindow::ReadWindow(const TexelLayout &layout, bool buffer, uint32_t width, uint32_t height, uint32_t depth,
                       uint64_t offset, uint64_t capacity)
    : row_(layout.copied_row_bytes(width)), rows_(layout.rows(height)), total_(0u), offset_(offset), end_(0u),
      left_(0u), right_(width), top_(0u), bottom_(height), front_(0u), back_(depth), first_line_(0u), line_end_(rows_)
{
    AV_SCOPE("ReadWindow::ReadWindow");
    total_ = static_cast<uint64_t>(row_) * rows_ * depth;
    const uint64_t asked = offset + capacity < offset ? UINT64_MAX : offset + capacity;
    end_ = asked < total_ ? asked : total_;
    if (total_ == 0u || layout.planar()) return;
    const uint64_t first = offset < total_ ? offset : total_ - 1u;
    const uint64_t last = end_ > first + 1u ? end_ - 1u : first;
    if (buffer) {
        left_ = static_cast<uint32_t>(first);
        right_ = static_cast<uint32_t>(last + 1u);
        return;
    }
    const uint32_t first_row = static_cast<uint32_t>(first / row_);
    const uint32_t last_row = static_cast<uint32_t>(last / row_);
    if (depth > 1u) {
        front_ = first_row / rows_;
        back_ = last_row / rows_ + 1u;
        return;
    }
    const uint32_t texels = layout.element_height();
    first_line_ = first_row;
    line_end_ = last_row + 1u;
    top_ = first_row * texels;
    bottom_ = line_end_ * texels < height ? line_end_ * texels : height;
}

uint64_t ReadWindow::total() const
{
    AV_SCOPE("ReadWindow::total");
    return total_;
}

uint32_t ReadWindow::row_bytes() const
{
    AV_SCOPE("ReadWindow::row_bytes");
    return row_;
}

uint32_t ReadWindow::slice_bytes() const
{
    AV_SCOPE("ReadWindow::slice_bytes");
    return row_ * rows_;
}

void ReadWindow::box(D3D11_BOX &box) const
{
    AV_SCOPE("ReadWindow::box");
    box = {left_, top_, front_, right_, bottom_, back_};
}

// Where the window's first byte is in the whole subresource, mapped with these pitches.
uint64_t ReadWindow::origin(uint64_t row_pitch, uint64_t depth_pitch) const
{
    AV_SCOPE("ReadWindow::origin");
    return front_ * depth_pitch + first_line_ * row_pitch + left_;
}

// Copies the asked bytes out of the staged window, whose first slice, block row and byte are the window's, and
// answers how many it copied.
uint64_t ReadWindow::copy(const MappedRows &rows, uint8_t *data, uint64_t row_pitch, uint64_t depth_pitch) const
{
    AV_SCOPE("ReadWindow::copy");
    for (uint32_t slice = front_; slice < back_; slice++)
        for (uint32_t line = first_line_; line < line_end_; line++) {
            const uint64_t from = (static_cast<uint64_t>(slice) * rows_ + line) * row_;
            const uint64_t first = from > offset_ ? from : offset_;
            const uint64_t last = from + row_ < end_ ? from + row_ : end_;
            if (first >= last) continue;
            const uint64_t staged = static_cast<uint64_t>(slice - front_) * depth_pitch +
                                    static_cast<uint64_t>(line - first_line_) * row_pitch + (first - from) - left_;
            rows.copy(data + (first - offset_), staged, last - first);
        }
    return end_ > offset_ ? end_ - offset_ : 0u;
}

}
