#include "executor/opencl/cl_buffer_bounds.hpp"
#include "harness/framework/test_registry.hpp"

#include <CL/cl.h>
#include <cstddef>
#include <cstdint>
#include <cstring>

using av::ClBufferBounds;

namespace {

struct FakeBuffer {
    std::size_t bytes = 0u;
    bool        answers = true;
};

cl_mem as_mem(FakeBuffer &buffer) { return reinterpret_cast<cl_mem>(&buffer); }

constexpr std::size_t most = ~std::size_t{0};

}

extern "C" cl_int clGetMemObjectInfo(cl_mem memobj, cl_mem_info what, size_t size, void *value, size_t *)
{
    const FakeBuffer *const buffer = reinterpret_cast<const FakeBuffer *>(memobj);
    if (!buffer->answers || what != CL_MEM_SIZE || size != sizeof buffer->bytes) return CL_INVALID_MEM_OBJECT;
    std::memcpy(value, &buffer->bytes, sizeof buffer->bytes);
    return CL_SUCCESS;
}

TEST(cl_buffer_bounds, a_range_up_to_the_last_byte_is_inside_and_one_more_byte_is_not)
{ FakeBuffer buffer;
  buffer.bytes = 256u;
  CHECK(ClBufferBounds::range_inside(as_mem(buffer), 0u, 256u));
  CHECK(ClBufferBounds::range_inside(as_mem(buffer), 255u, 1u));
  CHECK(ClBufferBounds::range_inside(as_mem(buffer), 256u, 0u));
  CHECK(!ClBufferBounds::range_inside(as_mem(buffer), 0u, 257u));
  CHECK(!ClBufferBounds::range_inside(as_mem(buffer), 255u, 2u));
  CHECK(!ClBufferBounds::range_inside(as_mem(buffer), 257u, 0u)); }

TEST(cl_buffer_bounds, a_range_whose_end_wraps_past_the_address_space_is_not_inside)
{ FakeBuffer buffer;
  buffer.bytes = 256u;
  CHECK(!ClBufferBounds::range_inside(as_mem(buffer), 16u, most));
  CHECK(!ClBufferBounds::range_inside(as_mem(buffer), most, 16u)); }

TEST(cl_buffer_bounds, a_buffer_whose_size_is_unknown_is_left_for_the_driver_to_judge)
{ FakeBuffer silent;
  silent.bytes = 16u;
  silent.answers = false;
  CHECK(ClBufferBounds::range_inside(as_mem(silent), 0u, most));
  CHECK(ClBufferBounds::range_inside(nullptr, 0u, most)); }

TEST(cl_buffer_bounds, a_rectangle_that_ends_on_the_last_byte_is_inside_and_one_past_it_is_not)
{ FakeBuffer buffer;
  buffer.bytes = 2u * 64u;
  const std::size_t region[3] = {16u, 4u, 2u};
  const std::size_t fits[3] = {0u, 0u, 0u};
  CHECK(ClBufferBounds::rect_inside(as_mem(buffer), fits, region, 16u, 64u));
  const std::size_t one_over[3] = {1u, 0u, 0u};
  CHECK(!ClBufferBounds::rect_inside(as_mem(buffer), one_over, region, 16u, 64u));
  const std::size_t row_over[3] = {0u, 1u, 0u};
  CHECK(!ClBufferBounds::rect_inside(as_mem(buffer), row_over, region, 16u, 64u)); }

TEST(cl_buffer_bounds, a_rectangle_with_pitches_that_overflow_is_not_inside)
{ FakeBuffer buffer;
  buffer.bytes = 4096u;
  const std::size_t origin[3] = {0u, 0u, 0u};
  const std::size_t region[3] = {1u, 3u, 3u};
  CHECK(!ClBufferBounds::rect_inside(as_mem(buffer), origin, region, most / 2u, most));
  const std::size_t far[3] = {0u, 0u, most};
  const std::size_t one[3] = {1u, 1u, 1u};
  CHECK(!ClBufferBounds::rect_inside(as_mem(buffer), far, one, 16u, 64u)); }

TEST(cl_buffer_bounds, a_rectangle_the_driver_must_refuse_itself_is_passed_on)
{ FakeBuffer buffer;
  buffer.bytes = 64u;
  const std::size_t origin[3] = {0u, 0u, 0u};
  const std::size_t empty[3] = {16u, 0u, 1u};
  const std::size_t huge[3] = {4096u, 4096u, 1u};
  CHECK(ClBufferBounds::rect_inside(as_mem(buffer), origin, empty, 0u, 0u));
  CHECK(ClBufferBounds::rect_inside(as_mem(buffer), nullptr, huge, 0u, 0u));
  CHECK(ClBufferBounds::rect_inside(as_mem(buffer), origin, huge, 16u, 0u)); }
