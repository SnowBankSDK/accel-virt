#include "executor/opencl/cl_buffer_bounds.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/resources/cl_rect_pitches.hpp"

namespace av {

ClBufferBounds::ClBufferBounds(cl_mem buffer) : whole_(0u), known_(false)
{
    AV_SCOPE("ClBufferBounds::ClBufferBounds");
    known_ =
        buffer != nullptr && ::clGetMemObjectInfo(buffer, CL_MEM_SIZE, sizeof whole_, &whole_, nullptr) == CL_SUCCESS;
}

bool ClBufferBounds::range_inside(size_t offset, size_t size) const
{
    AV_SCOPE("ClBufferBounds::range_inside");
    if (!known_) return true;
    const size_t whole = whole_;
    return offset <= whole && size <= whole - offset;
}

bool ClBufferBounds::rect_inside(const size_t *origin, const size_t *region, size_t row_pitch,
                                 size_t slice_pitch) const
{
    AV_SCOPE("ClBufferBounds::rect_inside");
    if (!known_ || origin == nullptr || region == nullptr) return true;
    if (region[0] == 0u || region[1] == 0u || region[2] == 0u) return true;
    const ClRectPitches pitches(region, row_pitch, slice_pitch);
    if (!pitches.derived()) return false;
    if (!pitches.whole_rows()) return true;
    uint64_t first = 0u, end = 0u;
    return pitches.reach(origin, first, end) && end <= whole_;
}

}
