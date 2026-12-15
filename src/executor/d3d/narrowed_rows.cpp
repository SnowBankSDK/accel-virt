#include "executor/d3d/narrowed_rows.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint64_t told_texel = 12u;
constexpr uint64_t stored_texel = 16u;

}

NarrowedRows::NarrowedRows(uint64_t row_bytes, uint64_t slice_bytes, uint64_t row_pitch, uint64_t depth_pitch)
    : row_bytes_(row_bytes), slice_bytes_(slice_bytes), row_pitch_(row_pitch), depth_pitch_(depth_pitch),
      mapping_(nullptr)
{
    AV_SCOPE("NarrowedRows::NarrowedRows");
}

void NarrowedRows::open(const uint8_t *mapping)
{
    AV_SCOPE("NarrowedRows::open");
    mapping_ = mapping;
}

void NarrowedRows::copy(uint8_t *to, uint64_t offset, uint64_t size) const
{
    AV_SCOPE("NarrowedRows::copy");
    if (mapping_ == nullptr || row_bytes_ == 0u || slice_bytes_ == 0u) return;
    uint64_t copied = 0u;
    while (copied < size) {
        const uint64_t at = offset + copied;
        const uint64_t in_slice = at % slice_bytes_;
        const uint64_t in_row = in_slice % row_bytes_;
        const uint64_t in_texel = in_row % told_texel;
        const uint64_t left = size - copied;
        const uint64_t run = told_texel - in_texel < left ? told_texel - in_texel : left;
        const uint8_t *const from = mapping_ + (at / slice_bytes_) * depth_pitch_ + (in_slice / row_bytes_) * row_pitch_ +
                                    (in_row / told_texel) * stored_texel + in_texel;
        __builtin_memcpy(to + copied, from, run);
        copied += run;
    }
}

}
