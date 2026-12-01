#include "icd/opencl/cl_format_bytes.hpp"

#include "core/trace/function_scope.hpp"

#include <CL/cl_gl.h>

namespace av::clicd {

ClFormatBytes::ClFormatBytes(const cl_image_format &format) : format_(format)
{
    AV_SCOPE("ClFormatBytes::ClFormatBytes");
}

// Zero means the size is not one this driver can be sure of (padded, YUV or vendor orders); the caller asks the host.
uint32_t ClFormatBytes::bytes() const
{
    AV_SCOPE("ClFormatBytes::bytes");
    const uint32_t packed = packed_bytes();
    if (packed != 0u) return packed;
    return channels() * channel_bytes();
}

uint32_t ClFormatBytes::packed_bytes() const
{
    AV_SCOPE("ClFormatBytes::packed_bytes");
    const cl_channel_order order = format_.image_channel_order;
    switch (format_.image_channel_data_type) {
    case CL_UNORM_SHORT_565:
    case CL_UNORM_SHORT_555: return order == CL_RGB || order == CL_RGBx ? 2u : 0u;
    case CL_UNORM_INT_101010: return order == CL_RGB || order == CL_RGBx ? 4u : 0u;
    case CL_UNORM_INT_101010_2: return order == CL_RGBA ? 4u : 0u;
    case CL_UNORM_INT24: return order == CL_DEPTH || order == CL_DEPTH_STENCIL ? 4u : 0u;
    case CL_FLOAT: return order == CL_DEPTH_STENCIL ? 8u : 0u;
    default: return 0u;
    }
}

uint32_t ClFormatBytes::channels() const
{
    AV_SCOPE("ClFormatBytes::channels");
    switch (format_.image_channel_order) {
    case CL_R: case CL_A: case CL_INTENSITY: case CL_LUMINANCE: case CL_DEPTH: return 1u;
    case CL_RG: case CL_RA: return 2u;
    case CL_RGBA: case CL_BGRA: case CL_ARGB: case CL_ABGR: case CL_sRGBA: case CL_sBGRA: case CL_sRGBx: return 4u;
    default: return 0u;
    }
}

uint32_t ClFormatBytes::channel_bytes() const
{
    AV_SCOPE("ClFormatBytes::channel_bytes");
    switch (format_.image_channel_data_type) {
    case CL_SNORM_INT8: case CL_UNORM_INT8: case CL_SIGNED_INT8: case CL_UNSIGNED_INT8: return 1u;
    case CL_SNORM_INT16: case CL_UNORM_INT16: case CL_SIGNED_INT16: case CL_UNSIGNED_INT16: case CL_HALF_FLOAT:
        return 2u;
    case CL_SIGNED_INT32: case CL_UNSIGNED_INT32: case CL_FLOAT: return 4u;
    default: return 0u;
    }
}

}
