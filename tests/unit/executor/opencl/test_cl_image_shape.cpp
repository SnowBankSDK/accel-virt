#include "executor/opencl/cl_image_shape.hpp"
#include "harness/framework/test_registry.hpp"

#include <CL/cl.h>

#include <cstdint>

using av::ClImageShape;

namespace {

constexpr cl_uint no_query = 0u;

cl_mem handle(std::uintptr_t value) { return reinterpret_cast<cl_mem>(value); }

// What the driver answers about one image; refused names the one query it refuses, with refusal.
struct Image {
    cl_mem             mem = nullptr;
    cl_mem_object_type type = 0u;
    cl_image_format    format = {};
    size_t             width = 0u;
    size_t             height = 0u;
    size_t             depth = 0u;
    size_t             layers = 0u;
    size_t             row_pitch = 0u;
    cl_uint            refused = no_query;
    cl_int             refusal = CL_SUCCESS;
    cl_uint            queries = 0u;
};

Image image;

template <typename Value> cl_int answered(cl_uint name, const Value &value, size_t bytes, void *into)
{
    image.queries++;
    if (name == image.refused) return image.refusal;
    if (bytes != sizeof value || into == nullptr) return CL_INVALID_VALUE;
    *static_cast<Value *>(into) = value;
    return CL_SUCCESS;
}

Image a_1d_array()
{
    Image shaped;
    shaped.mem = handle(0x40u);
    shaped.type = CL_MEM_OBJECT_IMAGE1D_ARRAY;
    shaped.format = {CL_RGBA, CL_UNORM_INT8};
    shaped.width = 16u;
    shaped.layers = 3u;
    shaped.row_pitch = 256u;
    return shaped;
}

}

extern "C" CL_API_ENTRY cl_int CL_API_CALL clGetMemObjectInfo(cl_mem memobj, cl_mem_info name, size_t bytes,
                                                               void *value, size_t *)
{ if (memobj != image.mem) return CL_INVALID_MEM_OBJECT;
  if (name != CL_MEM_TYPE) return CL_INVALID_VALUE;
  return answered(name, image.type, bytes, value); }

extern "C" CL_API_ENTRY cl_int CL_API_CALL clGetImageInfo(cl_mem memobj, cl_image_info name, size_t bytes, void *value,
                                                           size_t *)
{ if (memobj != image.mem) return CL_INVALID_MEM_OBJECT;
  switch (name) {
  case CL_IMAGE_FORMAT: return answered(name, image.format, bytes, value);
  case CL_IMAGE_WIDTH: return answered(name, image.width, bytes, value);
  case CL_IMAGE_HEIGHT: return answered(name, image.height, bytes, value);
  case CL_IMAGE_DEPTH: return answered(name, image.depth, bytes, value);
  case CL_IMAGE_ARRAY_SIZE: return answered(name, image.layers, bytes, value);
  case CL_IMAGE_ROW_PITCH: return answered(name, image.row_pitch, bytes, value);
  default: return CL_INVALID_VALUE;
  } }

TEST(cl_image_shape, a_shape_read_from_nothing_is_empty)
{ const ClImageShape shape;
  CHECK_EQ(shape.desc().image_type, 0u);
  CHECK_EQ(shape.desc().image_width, 0u);
  CHECK_EQ(shape.format().image_channel_order, 0u); }

TEST(cl_image_shape, a_1d_image_array_reads_as_its_type_format_width_and_layers_with_packed_rows)
{ image = a_1d_array();
  ClImageShape shape;
  CHECK_EQ(shape.read(image.mem), CL_SUCCESS);
  CHECK_EQ(shape.format().image_channel_order, static_cast<cl_channel_order>(CL_RGBA));
  CHECK_EQ(shape.format().image_channel_data_type, static_cast<cl_channel_type>(CL_UNORM_INT8));
  CHECK_EQ(shape.desc().image_type, static_cast<cl_mem_object_type>(CL_MEM_OBJECT_IMAGE1D_ARRAY));
  CHECK_EQ(shape.desc().image_width, 16u);
  CHECK_EQ(shape.desc().image_height, 0u);
  CHECK_EQ(shape.desc().image_depth, 0u);
  CHECK_EQ(shape.desc().image_array_size, 3u);
  CHECK_EQ(shape.desc().image_row_pitch, 0u);
  CHECK_EQ(shape.desc().image_slice_pitch, 0u);
  CHECK_EQ(shape.desc().num_mip_levels, 0u);
  CHECK(shape.desc().mem_object == nullptr); }

TEST(cl_image_shape, a_3d_image_reads_its_height_and_depth)
{ image = Image{};
  image.mem = handle(0x80u);
  image.type = CL_MEM_OBJECT_IMAGE3D;
  image.format = {CL_R, CL_FLOAT};
  image.width = 8u;
  image.height = 4u;
  image.depth = 2u;
  ClImageShape shape;
  CHECK_EQ(shape.read(image.mem), CL_SUCCESS);
  CHECK_EQ(shape.desc().image_type, static_cast<cl_mem_object_type>(CL_MEM_OBJECT_IMAGE3D));
  CHECK_EQ(shape.format().image_channel_data_type, static_cast<cl_channel_type>(CL_FLOAT));
  CHECK_EQ(shape.desc().image_width, 8u);
  CHECK_EQ(shape.desc().image_height, 4u);
  CHECK_EQ(shape.desc().image_depth, 2u);
  CHECK_EQ(shape.desc().image_array_size, 0u); }

TEST(cl_image_shape, each_refused_query_returns_the_driver_s_answer_and_leaves_the_last_shape_whole)
{ const cl_uint queries[] = {CL_MEM_TYPE, CL_IMAGE_FORMAT, CL_IMAGE_WIDTH, CL_IMAGE_HEIGHT, CL_IMAGE_DEPTH,
                             CL_IMAGE_ARRAY_SIZE};
  for (const cl_uint query : queries) {
      image = a_1d_array();
      ClImageShape shape;
      CHECK_EQ(shape.read(image.mem), CL_SUCCESS);
      image.type = CL_MEM_OBJECT_IMAGE2D;
      image.width = 99u;
      image.layers = 7u;
      image.refused = query;
      image.refusal = CL_OUT_OF_RESOURCES;
      image.queries = 0u;
      CHECK_EQ(shape.read(image.mem), CL_OUT_OF_RESOURCES);
      CHECK(image.queries != 0u);
      CHECK_EQ(shape.desc().image_type, static_cast<cl_mem_object_type>(CL_MEM_OBJECT_IMAGE1D_ARRAY));
      CHECK_EQ(shape.desc().image_width, 16u);
      CHECK_EQ(shape.desc().image_array_size, 3u);
  } }

TEST(cl_image_shape, a_handle_the_driver_does_not_know_is_refused_as_it_answers)
{ image = a_1d_array();
  ClImageShape shape;
  CHECK_EQ(shape.read(handle(0x99u)), CL_INVALID_MEM_OBJECT);
  CHECK_EQ(shape.desc().image_type, 0u); }
