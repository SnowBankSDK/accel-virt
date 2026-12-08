#ifndef AV_CL_RECT_PITCHES_HPP
#define AV_CL_RECT_PITCHES_HPP

#include <stddef.h>
#include <stdint.h>

namespace av {

// One side of an OpenCL buffer rectangle (clEnqueueReadBufferRect, WriteBufferRect, CopyBufferRect): its region and
// the pitches it is laid out at, a pitch of 0 standing for the one the specification computes - a row of region[0]
// bytes and a slice of region[1] rows. A slice it computes that does not fit in 64 bits is no pitch at all, so
// nothing about the side can be derived from it.
class ClRectPitches {
public:
    ClRectPitches(const size_t *region, size_t row_pitch, size_t slice_pitch);

    [[nodiscard]] bool derived() const;
    [[nodiscard]] bool whole_rows() const;
    uint64_t           row() const;
    uint64_t           slice() const;
    [[nodiscard]] bool reach(const size_t *origin, uint64_t &first, uint64_t &end) const;

private:
    uint64_t line_;
    uint64_t rows_;
    uint64_t slices_;
    uint64_t row_;
    uint64_t tight_;
    uint64_t slice_;
    bool     derived_;
};

}

#endif
