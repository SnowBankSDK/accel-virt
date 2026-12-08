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
  CHECK(ClBufferBounds(as_mem(buffer)).range_inside(0u, 256u));
  CHECK(ClBufferBounds(as_mem(buffer)).range_inside(255u, 1u));
  CHECK(ClBufferBounds(as_mem(buffer)).range_inside(256u, 0u));
  CHECK(!ClBufferBounds(as_mem(buffer)).range_inside(0u, 257u));
  CHECK(!ClBufferBounds(as_mem(buffer)).range_inside(255u, 2u));
  CHECK(!ClBufferBounds(as_mem(buffer)).range_inside(257u, 0u)); }

TEST(cl_buffer_bounds, a_range_whose_end_wraps_past_the_address_space_is_not_inside)
{ FakeBuffer buffer;
  buffer.bytes = 256u;
  CHECK(!ClBufferBounds(as_mem(buffer)).range_inside(16u, most));
  CHECK(!ClBufferBounds(as_mem(buffer)).range_inside(most, 16u)); }

TEST(cl_buffer_bounds, a_buffer_whose_size_is_unknown_is_left_for_the_driver_to_judge)
{ FakeBuffer silent;
  silent.bytes = 16u;
  silent.answers = false;
  CHECK(ClBufferBounds(as_mem(silent)).range_inside(0u, most));
  CHECK(ClBufferBounds(nullptr).range_inside(0u, most)); }

TEST(cl_buffer_bounds, a_rectangle_that_ends_on_the_last_byte_is_inside_and_one_past_it_is_not)
{ FakeBuffer buffer;
  buffer.bytes = 2u * 64u;
  const std::size_t region[3] = {16u, 4u, 2u};
  const std::size_t fits[3] = {0u, 0u, 0u};
  CHECK(ClBufferBounds(as_mem(buffer)).rect_inside(fits, region, 16u, 64u));
  const std::size_t one_over[3] = {1u, 0u, 0u};
  CHECK(!ClBufferBounds(as_mem(buffer)).rect_inside(one_over, region, 16u, 64u));
  const std::size_t row_over[3] = {0u, 1u, 0u};
  CHECK(!ClBufferBounds(as_mem(buffer)).rect_inside(row_over, region, 16u, 64u)); }

TEST(cl_buffer_bounds, a_rectangle_with_pitches_that_overflow_is_not_inside)
{ FakeBuffer buffer;
  buffer.bytes = 4096u;
  const std::size_t origin[3] = {0u, 0u, 0u};
  const std::size_t region[3] = {1u, 3u, 3u};
  CHECK(!ClBufferBounds(as_mem(buffer)).rect_inside(origin, region, most / 2u, most));
  const std::size_t far[3] = {0u, 0u, most};
  const std::size_t one[3] = {1u, 1u, 1u};
  CHECK(!ClBufferBounds(as_mem(buffer)).rect_inside(far, one, 16u, 64u)); }

TEST(cl_buffer_bounds, a_row_pitch_whose_computed_slice_pitch_wraps_is_not_inside)
{ FakeBuffer buffer;
  buffer.bytes = 4096u;
  const std::size_t origin[3] = {0u, 0u, 0u};
  const std::size_t two_rows[3] = {1u, 2u, 1u};
  constexpr std::size_t half = std::size_t{1} << 63u;
  CHECK(!ClBufferBounds(as_mem(buffer)).rect_inside(origin, two_rows, half, 0u));
  CHECK(!ClBufferBounds(as_mem(buffer)).rect_inside(origin, two_rows, half, 4096u));
  const std::size_t one_row[3] = {1u, 1u, 1u};
  CHECK(ClBufferBounds(as_mem(buffer)).rect_inside(origin, one_row, 4096u, 0u)); }

TEST(cl_buffer_bounds, the_slice_pitch_computed_for_a_row_pitch_steps_whole_slices_of_those_rows)
{ FakeBuffer buffer;
  buffer.bytes = 2u * 4u * 32u;
  const std::size_t origin[3] = {0u, 0u, 0u};
  const std::size_t region[3] = {16u, 4u, 2u};
  CHECK(ClBufferBounds(as_mem(buffer)).rect_inside(origin, region, 32u, 0u));
  const std::size_t one_more[3] = {16u, 4u, 3u};
  CHECK(!ClBufferBounds(as_mem(buffer)).rect_inside(origin, one_more, 32u, 0u)); }

TEST(cl_buffer_bounds, a_rectangle_the_driver_must_refuse_itself_is_passed_on)
{ FakeBuffer buffer;
  buffer.bytes = 64u;
  const std::size_t origin[3] = {0u, 0u, 0u};
  const std::size_t empty[3] = {16u, 0u, 1u};
  const std::size_t huge[3] = {4096u, 4096u, 1u};
  CHECK(ClBufferBounds(as_mem(buffer)).rect_inside(origin, empty, 0u, 0u));
  CHECK(ClBufferBounds(as_mem(buffer)).rect_inside(nullptr, huge, 0u, 0u));
  CHECK(ClBufferBounds(as_mem(buffer)).rect_inside(origin, huge, 16u, 0u)); }
