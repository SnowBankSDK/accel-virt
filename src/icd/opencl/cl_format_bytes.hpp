#ifndef AV_CLICD_CL_FORMAT_BYTES_HPP
#define AV_CLICD_CL_FORMAT_BYTES_HPP

#include <CL/cl.h>

#include <stdint.h>

namespace av::clicd {

class ClFormatBytes {
public:
    explicit ClFormatBytes(const cl_image_format &format);

    uint32_t bytes() const;

private:
    uint32_t packed_bytes() const;
    uint32_t channels() const;
    uint32_t channel_bytes() const;

    cl_image_format format_;
};

}

#endif
