#include "icd/opencl/cl_image_region.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/resources/pitched_extent.hpp"

namespace av::clicd {

ClImageRegion::ClImageRegion(cl_mem_object_type type, const size_t *origin, const size_t *region, size_t row_pitch,
                             size_t slice_pitch, size_t element_bytes)
    : type_(type), origin_{origin[0], origin[1], origin[2]}, region_{region[0], region[1], region[2]},
      row_pitch_(row_pitch), slice_pitch_(slice_pitch), element_bytes_(element_bytes)
{
    AV_SCOPE("ClImageRegion::ClImageRegion");
}

bool ClImageRegion::valid() const
{
    AV_SCOPE("ClImageRegion::valid");
    if (element_bytes_ == 0u || region_[0] == 0u || region_[1] == 0u || region_[2] == 0u)
        return false;
    size_t packed_row = 0u;
    if (__builtin_mul_overflow(region_[0], element_bytes_, &packed_row)) return false;
    if (row_pitch_ != 0u && row_pitch_ < packed_row) return false;
    const bool layers = type_ == CL_MEM_OBJECT_IMAGE1D_ARRAY;
    if (layers && region_[2] != 1u) return false;
    const size_t row = row_pitch_ != 0u ? row_pitch_ : packed_row;
    size_t       least_slice = row;
    if (!layers && __builtin_mul_overflow(row, region_[1], &least_slice)) return false;
    if (slice_pitch_ != 0u && slice_pitch_ < least_slice) return false;
    size_t span = 0u, reach = 0u;
    return !__builtin_mul_overflow(row_pitch(), region_[1], &span) &&
           !__builtin_mul_overflow(slice_pitch(), region_[2], &reach);
}

size_t ClImageRegion::width() const
{
    AV_SCOPE("ClImageRegion::width");
    return region_[0];
}

size_t ClImageRegion::rows() const
{
    AV_SCOPE("ClImageRegion::rows");
    return region_[1];
}

size_t ClImageRegion::slices() const
{
    AV_SCOPE("ClImageRegion::slices");
    return region_[2];
}

size_t ClImageRegion::element_bytes() const
{
    AV_SCOPE("ClImageRegion::element_bytes");
    return element_bytes_;
}

size_t ClImageRegion::row_bytes() const
{
    AV_SCOPE("ClImageRegion::row_bytes");
    return region_[0] * element_bytes_;
}

size_t ClImageRegion::row_pitch() const
{
    AV_SCOPE("ClImageRegion::row_pitch");
    const size_t row = row_pitch_ != 0u ? row_pitch_ : row_bytes();
    return type_ == CL_MEM_OBJECT_IMAGE1D_ARRAY && slice_pitch_ != 0u ? slice_pitch_ : row;
}

size_t ClImageRegion::slice_pitch() const
{
    AV_SCOPE("ClImageRegion::slice_pitch");
    if (type_ == CL_MEM_OBJECT_IMAGE1D_ARRAY || slice_pitch_ == 0u) return row_pitch() * region_[1];
    return slice_pitch_;
}

bool ClImageRegion::rows_packed() const
{
    AV_SCOPE("ClImageRegion::rows_packed");
    return row_pitch() == row_bytes();
}

size_t ClImageRegion::row_offset(size_t row, size_t slice) const
{
    AV_SCOPE("ClImageRegion::row_offset");
    return slice * slice_pitch() + row * row_pitch();
}

void ClImageRegion::origin_of(size_t x, size_t row, size_t slice, size_t *into) const
{
    AV_SCOPE("ClImageRegion::origin_of");
    into[0] = origin_[0] + x;
    into[1] = origin_[1] + row;
    into[2] = origin_[2] + slice;
}

bool ClImageRegion::offset_of(const size_t *point, size_t &offset) const
{
    AV_SCOPE("ClImageRegion::offset_of");
    const PitchedExtent extent(row_bytes(), region_[1], region_[2], row_pitch(), slice_pitch());
    uint64_t            at = 0u, in_row = 0u;
    size_t              sum = 0u;
    if (!extent.offset_of(point[1], point[2], at) || __builtin_mul_overflow(uint64_t{point[0]}, element_bytes_, &in_row) ||
        __builtin_add_overflow(at, in_row, &sum))
        return false;
    offset = sum;
    return true;
}

bool ClImageRegion::slices_are_whole_rows() const
{
    AV_SCOPE("ClImageRegion::slices_are_whole_rows");
    const size_t row = row_pitch();
    return row != 0u && slice_pitch() % row == 0u;
}

}
