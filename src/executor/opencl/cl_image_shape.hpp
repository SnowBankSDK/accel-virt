#ifndef AV_CL_IMAGE_SHAPE_HPP
#define AV_CL_IMAGE_SHAPE_HPP

#include <CL/cl.h>

namespace av {

// The type, format and extent of an image the driver made, read back from it, to make an image its bytes can be copied
// to and from. Pitches and mip levels are left out: what is made from it is made from packed bytes of one level.
class ClImageShape {
public:
    ClImageShape();

    [[nodiscard]] cl_int   read(cl_mem image);
    const cl_image_format &format() const;
    const cl_image_desc   &desc() const;

private:
    cl_image_format format_;
    cl_image_desc   desc_;
};

}

#endif
