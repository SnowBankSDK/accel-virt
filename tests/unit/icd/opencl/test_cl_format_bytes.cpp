#include "harness/framework/test_registry.hpp"
#include "icd/opencl/cl_format_bytes.hpp"

#include <CL/cl_ext.h>
#include <CL/cl_gl.h>

#include <cstdint>

using av::clicd::ClFormatBytes;

namespace {

std::uint32_t bytes_of(cl_channel_order order, cl_channel_type type)
{
    return ClFormatBytes(cl_image_format{order, type}).bytes();
}

}

TEST(cl_format_bytes, a_format_of_whole_channels_is_its_channels_times_their_width)
{ CHECK_EQ(bytes_of(CL_R, CL_UNORM_INT8), 1u);
  CHECK_EQ(bytes_of(CL_A, CL_SNORM_INT8), 1u);
  CHECK_EQ(bytes_of(CL_INTENSITY, CL_HALF_FLOAT), 2u);
  CHECK_EQ(bytes_of(CL_LUMINANCE, CL_FLOAT), 4u);
  CHECK_EQ(bytes_of(CL_RG, CL_SIGNED_INT8), 2u);
  CHECK_EQ(bytes_of(CL_RA, CL_UNSIGNED_INT16), 4u);
  CHECK_EQ(bytes_of(CL_RGBA, CL_UNSIGNED_INT8), 4u);
  CHECK_EQ(bytes_of(CL_RGBA, CL_SNORM_INT16), 8u);
  CHECK_EQ(bytes_of(CL_RGBA, CL_UNORM_INT16), 8u);
  CHECK_EQ(bytes_of(CL_RGBA, CL_SIGNED_INT16), 8u);
  CHECK_EQ(bytes_of(CL_RGBA, CL_FLOAT), 16u);
  CHECK_EQ(bytes_of(CL_RGBA, CL_SIGNED_INT32), 16u);
  CHECK_EQ(bytes_of(CL_BGRA, CL_UNORM_INT8), 4u);
  CHECK_EQ(bytes_of(CL_ARGB, CL_UNSIGNED_INT32), 16u);
  CHECK_EQ(bytes_of(CL_ABGR, CL_UNORM_INT8), 4u);
  CHECK_EQ(bytes_of(CL_sRGBA, CL_UNORM_INT8), 4u);
  CHECK_EQ(bytes_of(CL_sBGRA, CL_UNORM_INT8), 4u);
  CHECK_EQ(bytes_of(CL_sRGBx, CL_UNORM_INT8), 4u); }

TEST(cl_format_bytes, a_depth_format_is_its_one_channel_and_a_depth_stencil_one_its_packed_texel)
{ CHECK_EQ(bytes_of(CL_DEPTH, CL_UNORM_INT16), 2u);
  CHECK_EQ(bytes_of(CL_DEPTH, CL_FLOAT), 4u);
  CHECK_EQ(bytes_of(CL_DEPTH, CL_UNORM_INT24), 4u);
  CHECK_EQ(bytes_of(CL_DEPTH_STENCIL, CL_UNORM_INT24), 4u);
  CHECK_EQ(bytes_of(CL_DEPTH_STENCIL, CL_FLOAT), 8u);
  CHECK_EQ(bytes_of(CL_DEPTH_STENCIL, CL_UNORM_INT16), 0u); }

TEST(cl_format_bytes, a_packed_format_is_its_packed_texel_only_with_the_order_it_packs)
{ CHECK_EQ(bytes_of(CL_RGB, CL_UNORM_SHORT_565), 2u);
  CHECK_EQ(bytes_of(CL_RGBx, CL_UNORM_SHORT_555), 2u);
  CHECK_EQ(bytes_of(CL_RGB, CL_UNORM_INT_101010), 4u);
  CHECK_EQ(bytes_of(CL_RGBx, CL_UNORM_INT_101010), 4u);
  CHECK_EQ(bytes_of(CL_RGBA, CL_UNORM_INT_101010_2), 4u);
  CHECK_EQ(bytes_of(CL_RGBA, CL_UNORM_SHORT_565), 0u);
  CHECK_EQ(bytes_of(CL_R, CL_UNORM_INT_101010), 0u);
  CHECK_EQ(bytes_of(CL_RGB, CL_UNORM_INT_101010_2), 0u);
  CHECK_EQ(bytes_of(CL_RGBA, CL_UNORM_INT24), 0u); }

TEST(cl_format_bytes, a_padded_three_channel_or_foreign_format_is_left_to_the_host)
{ CHECK_EQ(bytes_of(CL_RGB, CL_UNORM_INT8), 0u);
  CHECK_EQ(bytes_of(CL_Rx, CL_UNORM_INT8), 0u);
  CHECK_EQ(bytes_of(CL_RGx, CL_FLOAT), 0u);
  CHECK_EQ(bytes_of(CL_RGBx, CL_UNORM_INT8), 0u);
  CHECK_EQ(bytes_of(CL_sRGB, CL_UNORM_INT8), 0u);
  CHECK_EQ(bytes_of(CL_NV12_INTEL, CL_UNORM_INT8), 0u);
  CHECK_EQ(bytes_of(CL_RGBA, 0x4000u), 0u);
  CHECK_EQ(bytes_of(0x4000u, CL_UNORM_INT8), 0u); }
