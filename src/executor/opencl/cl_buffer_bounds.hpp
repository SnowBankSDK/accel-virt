#ifndef AV_DEVICE_EXECUTOR_CL_BUFFER_BOUNDS_HPP
#define AV_DEVICE_EXECUTOR_CL_BUFFER_BOUNDS_HPP

#include <CL/cl.h>

#include <stddef.h>
#include <stdint.h>

namespace av {

class ClBufferBounds {
public:
    explicit ClBufferBounds(cl_mem buffer);

    [[nodiscard]] bool range_inside(size_t offset, size_t size) const;
    [[nodiscard]] bool rect_inside(const size_t *origin, const size_t *region, size_t row_pitch,
                                   size_t slice_pitch) const;

private:
    size_t whole_;
    bool   known_;
};

}

#endif
