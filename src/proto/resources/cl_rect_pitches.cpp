#include "proto/resources/cl_rect_pitches.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/resources/pitched_extent.hpp"

namespace av {

ClRectPitches::ClRectPitches(const size_t *region, size_t row_pitch, size_t slice_pitch)
    : line_(region[0]), rows_(region[1]), slices_(region[2]), row_(row_pitch != 0u ? row_pitch : region[0]),
      tight_(0u), slice_(slice_pitch), derived_(false)
{
    AV_SCOPE("ClRectPitches::ClRectPitches");
    derived_ = !__builtin_mul_overflow(rows_, row_, &tight_);
    if (slice_ == 0u) slice_ = tight_;
}

bool ClRectPitches::derived() const
{
    AV_SCOPE("ClRectPitches::derived");
    return derived_;
}

bool ClRectPitches::whole_rows() const
{
    AV_SCOPE("ClRectPitches::whole_rows");
    return derived_ && row_ >= line_ && slice_ >= tight_;
}

uint64_t ClRectPitches::row() const
{
    AV_SCOPE("ClRectPitches::row");
    return row_;
}

uint64_t ClRectPitches::slice() const
{
    AV_SCOPE("ClRectPitches::slice");
    return slice_;
}

bool ClRectPitches::reach(const size_t *origin, uint64_t &first, uint64_t &end) const
{
    AV_SCOPE("ClRectPitches::reach");
    const PitchedExtent extent(line_, rows_, slices_, row_, slice_);
    return derived_ && extent.offset_of(origin[1], origin[2], first) &&
           !__builtin_add_overflow(first, static_cast<uint64_t>(origin[0]), &first) && extent.end(first, end);
}

}
