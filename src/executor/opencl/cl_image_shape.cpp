#include "executor/opencl/cl_image_shape.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

ClImageShape::ClImageShape() : format_(), desc_()
{
    AV_SCOPE("ClImageShape::ClImageShape");
}

// The shape changes only once every query has answered, so a refused read leaves the last one whole.
cl_int ClImageShape::read(cl_mem image)
{
    AV_SCOPE("ClImageShape::read");
    cl_mem_object_type type = 0u;
    cl_image_format    format = {};
    size_t             width = 0u, height = 0u, depth = 0u, layers = 0u;
    cl_int             answer = ::clGetMemObjectInfo(image, CL_MEM_TYPE, sizeof type, &type, nullptr);
    if (answer == CL_SUCCESS) answer = ::clGetImageInfo(image, CL_IMAGE_FORMAT, sizeof format, &format, nullptr);
    if (answer == CL_SUCCESS) answer = ::clGetImageInfo(image, CL_IMAGE_WIDTH, sizeof width, &width, nullptr);
    if (answer == CL_SUCCESS) answer = ::clGetImageInfo(image, CL_IMAGE_HEIGHT, sizeof height, &height, nullptr);
    if (answer == CL_SUCCESS) answer = ::clGetImageInfo(image, CL_IMAGE_DEPTH, sizeof depth, &depth, nullptr);
    if (answer == CL_SUCCESS) answer = ::clGetImageInfo(image, CL_IMAGE_ARRAY_SIZE, sizeof layers, &layers, nullptr);
    if (answer != CL_SUCCESS) return answer;
    format_ = format;
    desc_ = cl_image_desc{};
    desc_.image_type = type;
    desc_.image_width = width;
    desc_.image_height = height;
    desc_.image_depth = depth;
    desc_.image_array_size = layers;
    return CL_SUCCESS;
}

const cl_image_format &ClImageShape::format() const
{
    AV_SCOPE("ClImageShape::format");
    return format_;
}

const cl_image_desc &ClImageShape::desc() const
{
    AV_SCOPE("ClImageShape::desc");
    return desc_;
}

}
