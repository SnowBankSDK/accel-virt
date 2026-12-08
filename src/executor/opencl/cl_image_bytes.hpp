#ifndef AV_CL_IMAGE_BYTES_HPP
#define AV_CL_IMAGE_BYTES_HPP

#include <CL/cl.h>

#include <stdint.h>

namespace av {

// The bytes the host's image of a description holds, counted by the dimensions its type uses: OpenCL has the driver
// ignore image_height, image_depth and image_array_size where the type has no such dimension, so a guest may set them
// to anything. A size past 64 bits, or a type no image has, is unrepresentable, more than any ledger admits.
class ClImageBytes {
public:
    static constexpr uint64_t unrepresentable = ~uint64_t{0};

    ClImageBytes(const cl_image_format *format, const cl_image_desc *desc);

    uint64_t bytes() const;

private:
    uint32_t texel_bytes() const;
    bool     extent(uint64_t &height, uint64_t &depth, uint64_t &layers) const;

    const cl_image_format *format_;
    const cl_image_desc   *desc_;
};

}

#endif
