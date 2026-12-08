#include "core/support/keyed_slots.hpp"
#include "executor/host_object_registry.hpp"
#include "executor/opencl/cl_read_ahead.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "proto/generated/opencl/cl_dispatch_server.h"

#include <CL/cl.h>

#include <cstddef>
#include <cstdint>

// The OpenCL loader keeps the platform list it builds for the process, and the ICDs it loads for it allocate
// at load and are unloaded before the leak check.
extern "C" const char *__lsan_default_suppressions(void);
extern "C" const char *__lsan_default_suppressions(void)
{
    return "leak:libOpenCL\n"
           "leak:intelocl\n"
           "leak:libigdrcl\n"
           "leak:libnvidia\n";
}

using av::ClReadAhead;

namespace {

constexpr std::size_t buffer_bytes = 3u * 65536u;

class HostBuffer {
public:
    explicit HostBuffer(std::size_t bytes = buffer_bytes, cl_mem_flags filled = CL_MEM_COPY_HOST_PTR)
        : context_(nullptr), queue_(nullptr), buffer_(nullptr)
    {
        cl_platform_id platforms[8] = {};
        cl_uint        count = 0u;
        if (clGetPlatformIDs(8u, platforms, &count) != CL_SUCCESS) return;
        for (cl_uint index = 0u; index < count && buffer_ == nullptr; index++) {
            cl_device_id device = nullptr;
            if (clGetDeviceIDs(platforms[index], CL_DEVICE_TYPE_GPU, 1u, &device, nullptr) != CL_SUCCESS) continue;
            cl_int made = CL_SUCCESS;
            context_ = clCreateContext(nullptr, 1u, &device, nullptr, nullptr, &made);
            if (context_ == nullptr) continue;
            queue_ = clCreateCommandQueueWithProperties(context_, device, nullptr, &made);
            static std::uint8_t pattern[buffer_bytes];
            for (std::size_t i = 0u; i < buffer_bytes; i++) pattern[i] = static_cast<std::uint8_t>(i % 251u);
            buffer_ = clCreateBuffer(context_, CL_MEM_READ_WRITE | filled, bytes, pattern, &made);
        }
    }
    ~HostBuffer()
    {
        if (buffer_ != nullptr) clReleaseMemObject(buffer_);
        if (queue_ != nullptr) clReleaseCommandQueue(queue_);
        if (context_ != nullptr) clReleaseContext(context_);
    }
    HostBuffer(const HostBuffer &) = delete;
    HostBuffer &operator=(const HostBuffer &) = delete;

    bool             made() const { return queue_ != nullptr && buffer_ != nullptr; }
    cl_command_queue queue() const { return queue_; }
    cl_mem           buffer() const { return buffer_; }
    void             scribble(std::uint8_t value)
    {
        static_cast<void>(clEnqueueWriteBuffer(queue_, buffer_, CL_TRUE, 0u, 1u, &value, 0u, nullptr, nullptr));
    }

private:
    cl_context       context_;
    cl_command_queue queue_;
    cl_mem           buffer_;
};

class Shares {
public:
    Shares() : blocks_(), held_(blocks_, av::Pool::paged) {}

    const av::KeyedSlots<std::uint64_t, std::uint64_t> &held() const { return held_; }
    void hold(cl_mem memory)
    { std::uint32_t slot = 0u;
      CHECK_STATUS(held_.insert(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(memory)), 1u, slot),
                   av::Status::ok); }
    void close(cl_mem memory) { CHECK(held_.erase(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(memory)))); }

private:
    av::MockPlatform                             blocks_;
    av::KeyedSlots<std::uint64_t, std::uint64_t> held_;
};

std::uint64_t queue_key(cl_command_queue queue) { return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(queue)); }

using Handles = av::HostObjectRegistry<std::uint64_t, av::clproto::HandleKind, void *>;

class Queues {
public:
    Queues() : blocks_(), held_(blocks_) {}

    const Handles &held() const { return held_; }
    void open(cl_command_queue queue)
    { CHECK_STATUS(held_.remember(queue_key(queue), av::clproto::HandleKind::command_queue, 0u, queue), av::Status::ok); }
    void close(cl_command_queue queue) { held_.forget(queue_key(queue)); }

private:
    av::MockPlatform blocks_;
    Handles          held_;
};

bool holds_pattern(const std::uint8_t *bytes, std::size_t offset, std::size_t size)
{
    for (std::size_t i = 0u; i < size; i++)
        if (bytes[i] != static_cast<std::uint8_t>((offset + i) % 251u)) return false;
    return true;
}

}

TEST(cl_read_ahead_read, declines_an_empty_or_oversized_read_and_one_with_nowhere_to_go)
{ Shares shares;
  Queues queues;
  ClReadAhead ahead(shares.held(), queues.held());
  std::uint8_t into[16] = {};
  cl_int result = 7;
  CHECK(!ahead.read(nullptr, nullptr, 0u, 0u, into, result));
  CHECK(!ahead.read(nullptr, nullptr, 0u, ClReadAhead::cache_bytes + 1u, into, result));
  CHECK(!ahead.read(nullptr, nullptr, 0u, 16u, nullptr, result));
  CHECK(!ahead.read(nullptr, nullptr, 0u, 16u, into, result));
  CHECK_EQ(result, 7);
  ahead.forget(); }

TEST(cl_read_ahead_read, serves_the_pieces_after_the_first_from_the_copy)
{ HostBuffer host;
  if (!host.made()) return;
  Shares shares;
  Queues queues;
  queues.open(host.queue());
  ClReadAhead ahead(shares.held(), queues.held());
  std::uint8_t piece[4096] = {};
  cl_int result = 1;
  CHECK(ahead.read(host.queue(), host.buffer(), 1000u, sizeof piece, piece, result));
  CHECK_EQ(result, CL_SUCCESS);
  CHECK(holds_pattern(piece, 1000u, sizeof piece));
  host.scribble(0xEEu);
  result = 1;
  CHECK(ahead.read(host.queue(), host.buffer(), 1000u + 4096u, sizeof piece, piece, result));
  CHECK_EQ(result, CL_SUCCESS);
  CHECK(holds_pattern(piece, 1000u + 4096u, sizeof piece));
  std::uint8_t last = 0u;
  CHECK(ahead.read(host.queue(), host.buffer(), buffer_bytes - 1u, 1u, &last, result));
  CHECK_EQ(last, static_cast<std::uint8_t>((buffer_bytes - 1u) % 251u));
  std::uint8_t first[8] = {};
  CHECK(ahead.read(host.queue(), host.buffer(), 0u, sizeof first, first, result));
  CHECK_EQ(first[0], 0xEEu);
  CHECK(holds_pattern(first + 1u, 1u, sizeof first - 1u)); }

TEST(cl_read_ahead_read, a_read_that_is_the_rest_of_the_buffer_or_past_it_is_the_caller_s)
{ HostBuffer host;
  if (!host.made()) return;
  Shares shares;
  Queues queues;
  queues.open(host.queue());
  ClReadAhead ahead(shares.held(), queues.held());
  static std::uint8_t rest[buffer_bytes];
  cl_int result = 1;
  CHECK(!ahead.read(host.queue(), host.buffer(), 0u, buffer_bytes, rest, result));
  CHECK(!ahead.read(host.queue(), host.buffer(), buffer_bytes - 16u, 16u, rest, result));
  CHECK(!ahead.read(host.queue(), host.buffer(), buffer_bytes, 1u, rest, result));
  CHECK_EQ(result, 1); }

TEST(cl_read_ahead_forget, a_forgotten_copy_is_never_served)
{ HostBuffer host;
  if (!host.made()) return;
  Shares shares;
  Queues queues;
  queues.open(host.queue());
  ClReadAhead ahead(shares.held(), queues.held());
  std::uint8_t piece[64] = {};
  cl_int result = 1;
  CHECK(ahead.read(host.queue(), host.buffer(), 0u, sizeof piece, piece, result));
  host.scribble(0x11u);
  ahead.forget();
  CHECK(ahead.read(host.queue(), host.buffer(), 0u, sizeof piece, piece, result));
  CHECK_EQ(piece[0], 0x11u);
  CHECK(holds_pattern(piece + 1u, 1u, sizeof piece - 1u)); }

TEST(cl_read_ahead_read, the_copy_grows_to_a_larger_buffer_s_read_ahead)
{ HostBuffer small(8192u);
  HostBuffer large;
  if (!small.made() || !large.made()) return;
  Shares shares;
  Queues queues;
  queues.open(small.queue());
  ClReadAhead ahead(shares.held(), queues.held());
  std::uint8_t piece[4096] = {};
  cl_int result = 1;
  CHECK(ahead.read(small.queue(), small.buffer(), 0u, 16u, piece, result));
  CHECK(holds_pattern(piece, 0u, 16u));
  queues.close(small.queue());
  queues.open(large.queue());
  CHECK(ahead.read(large.queue(), large.buffer(), 0u, sizeof piece, piece, result));
  CHECK(holds_pattern(piece, 0u, sizeof piece));
  result = 1;
  CHECK(ahead.read(large.queue(), large.buffer(), buffer_bytes - sizeof piece, sizeof piece, piece, result));
  CHECK_EQ(result, CL_SUCCESS);
  CHECK(holds_pattern(piece, buffer_bytes - sizeof piece, sizeof piece)); }

TEST(cl_read_ahead_read, memory_a_share_holds_and_every_sub_buffer_of_it_is_read_by_the_caller_each_time)
{ HostBuffer host;
  if (!host.made()) return;
  Shares shares;
  shares.hold(host.buffer());
  Queues queues;
  queues.open(host.queue());
  ClReadAhead ahead(shares.held(), queues.held());
  std::uint8_t piece[64] = {};
  cl_int result = 1;
  CHECK(!ahead.read(host.queue(), host.buffer(), 0u, sizeof piece, piece, result));
  const cl_buffer_region region = {65536u, 65536u};
  cl_int made = CL_INVALID_VALUE;
  cl_mem const part = clCreateSubBuffer(host.buffer(), CL_MEM_READ_WRITE, CL_BUFFER_CREATE_TYPE_REGION, &region, &made);
  CHECK(part != nullptr);
  CHECK(!ahead.read(host.queue(), part, 0u, sizeof piece, piece, result));
  CHECK_EQ(result, 1);
  shares.close(host.buffer());
  CHECK(ahead.read(host.queue(), part, 0u, sizeof piece, piece, result));
  CHECK_EQ(result, CL_SUCCESS);
  CHECK(holds_pattern(piece, 65536u, sizeof piece));
  if (part != nullptr) clReleaseMemObject(part); }

TEST(cl_read_ahead_read, a_buffer_over_host_memory_in_place_is_read_by_the_caller_each_time)
{ HostBuffer host(buffer_bytes, CL_MEM_USE_HOST_PTR);
  if (!host.made()) return;
  Shares shares;
  Queues queues;
  queues.open(host.queue());
  ClReadAhead ahead(shares.held(), queues.held());
  std::uint8_t piece[64] = {};
  cl_int result = 1;
  CHECK(!ahead.read(host.queue(), host.buffer(), 0u, sizeof piece, piece, result));
  CHECK(!ahead.read(host.queue(), host.buffer(), sizeof piece, sizeof piece, piece, result));
  CHECK_EQ(result, 1); }

TEST(cl_read_ahead_read, with_a_second_queue_in_the_session_every_read_is_the_caller_s)
{ HostBuffer host;
  HostBuffer other;
  if (!host.made() || !other.made()) return;
  Shares shares;
  Queues queues;
  queues.open(host.queue());
  queues.open(other.queue());
  ClReadAhead ahead(shares.held(), queues.held());
  std::uint8_t piece[4096] = {};
  cl_int result = 1;
  CHECK(!ahead.read(host.queue(), host.buffer(), 0u, sizeof piece, piece, result));
  CHECK(!ahead.read(host.queue(), host.buffer(), sizeof piece, sizeof piece, piece, result));
  CHECK_EQ(result, 1);
  queues.close(other.queue());
  CHECK(ahead.read(host.queue(), host.buffer(), 0u, sizeof piece, piece, result));
  CHECK_EQ(result, CL_SUCCESS);
  CHECK(holds_pattern(piece, 0u, sizeof piece)); }

TEST(cl_read_ahead_read, a_queue_that_runs_out_of_order_leaves_every_read_to_the_caller)
{ HostBuffer host;
  if (!host.made()) return;
  cl_context   context = nullptr;
  cl_device_id device = nullptr;
  CHECK_EQ(clGetCommandQueueInfo(host.queue(), CL_QUEUE_CONTEXT, sizeof context, &context, nullptr), CL_SUCCESS);
  CHECK_EQ(clGetCommandQueueInfo(host.queue(), CL_QUEUE_DEVICE, sizeof device, &device, nullptr), CL_SUCCESS);
  const cl_queue_properties out_of_order[] = {CL_QUEUE_PROPERTIES, CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 0u};
  cl_int made = CL_INVALID_VALUE;
  cl_command_queue const queue = clCreateCommandQueueWithProperties(context, device, out_of_order, &made);
  if (queue == nullptr) return;
  Shares shares;
  Queues queues;
  queues.open(queue);
  ClReadAhead ahead(shares.held(), queues.held());
  std::uint8_t piece[64] = {};
  cl_int result = 1;
  CHECK(!ahead.read(queue, host.buffer(), 0u, sizeof piece, piece, result));
  CHECK_EQ(result, 1);
  clReleaseCommandQueue(queue); }
