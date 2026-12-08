#include "core/log/driver_log.hpp"
#include "device/abi/av_executor.h"
#include "executor/executor_log.hpp"
#include "executor/opencl/opencl_backend.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <CL/cl.h>
#include <CL/cl_gl.h>

#include <cstdint>
#include <cstring>

using av::OpenClBackend;

extern "C" const char *av_test_asan_options(void);
extern "C" const char *av_test_asan_options(void)
{
    return "protect_shadow_gap=0:detect_leaks=0";
}

namespace {

constexpr std::uint64_t gl_objects = 0x0000000500000007u;
constexpr std::size_t   map_bytes = 4096u;
constexpr std::size_t   buffer_bytes = 1u << 20;

alignas(64) unsigned char host_objects[4u];
alignas(4096) std::uint8_t mapping[map_bytes];

struct FakeCl {
    std::uint32_t reads = 0u;
    std::uint32_t maps = 0u;
    std::uint32_t releases = 0u;
    std::uint32_t gl_releases = 0u;
};

FakeCl fake;

struct Lines {
    Lines() : sink(), executor(sink), log(executor.opencl()) {}

    av::RecordingLog sink;
    av::ExecutorLog  executor;
    av::DriverLog   &log;
};

cl_mem imported() { return reinterpret_cast<cl_mem>(&host_objects[0]); }
cl_mem guest_s() { return reinterpret_cast<cl_mem>(&host_objects[1]); }
cl_command_queue queue() { return reinterpret_cast<cl_command_queue>(&host_objects[2]); }
cl_event         marker() { return reinterpret_cast<cl_event>(&host_objects[3]); }
cl_command_queue second_queue() { return reinterpret_cast<cl_command_queue>(&mapping[0]); }

std::uint64_t address_of(const void *pointer) { return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pointer)); }

void *mapped(OpenClBackend &backend, cl_mem memory)
{
    cl_int error = CL_INVALID_VALUE;
    void *const at = backend.on_clEnqueueMapBuffer(queue(), memory, CL_TRUE, CL_MAP_WRITE, 0u, map_bytes, 0u, nullptr,
                                                   nullptr, &error);
    CHECK_EQ(error, CL_SUCCESS);
    return at;
}

}

namespace av {
struct OpenClBackendProbe {
    OpenClBackend &backend;

    Status share(cl_mem memory, std::uint64_t detail) const { return backend.hold_for_share(memory, detail); }
};
}

extern "C" {

CL_API_ENTRY void *CL_API_CALL clEnqueueMapBuffer(cl_command_queue, cl_mem, cl_bool, cl_map_flags, size_t, size_t,
                                                  cl_uint, const cl_event *, cl_event *, cl_int *errcode_ret)
{ fake.maps++;
  if (errcode_ret != nullptr) *errcode_ret = CL_SUCCESS;
  return mapping; }

CL_API_ENTRY cl_int CL_API_CALL clGetMemObjectInfo(cl_mem, cl_mem_info name, size_t size, void *value, size_t *)
{ if (name == CL_MEM_REFERENCE_COUNT && size >= sizeof(cl_uint)) {
      *static_cast<cl_uint *>(value) = 1u;
      return CL_SUCCESS;
  }
  if (name == CL_MEM_ASSOCIATED_MEMOBJECT && size >= sizeof(cl_mem)) {
      *static_cast<cl_mem *>(value) = nullptr;
      return CL_SUCCESS;
  }
  if (name == CL_MEM_SIZE && size >= sizeof(size_t)) {
      *static_cast<size_t *>(value) = buffer_bytes;
      return CL_SUCCESS;
  }
  if (name == CL_MEM_FLAGS && size >= sizeof(cl_mem_flags)) {
      *static_cast<cl_mem_flags *>(value) = CL_MEM_READ_WRITE;
      return CL_SUCCESS;
  }
  return CL_INVALID_VALUE; }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueReadBuffer(cl_command_queue, cl_mem, cl_bool, size_t, size_t size, void *ptr,
                                                    cl_uint, const cl_event *, cl_event *)
{ fake.reads++;
  std::memset(ptr, static_cast<int>(fake.reads), size);
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseMemObject(cl_mem)
{ fake.releases++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueReleaseGLObjects(cl_command_queue, cl_uint, const cl_mem *, cl_uint,
                                                         const cl_event *, cl_event *)
{ fake.gl_releases++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueMarkerWithWaitList(cl_command_queue, cl_uint, const cl_event *, cl_event *event)
{ *event = marker();
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clFlush(cl_command_queue) { return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clGetEventInfo(cl_event, cl_event_info, size_t, void *value, size_t *)
{ *static_cast<cl_int *>(value) = CL_COMPLETE;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseEvent(cl_event) { return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clGetCommandQueueInfo(cl_command_queue, cl_command_queue_info name, size_t size,
                                                      void *value, size_t *)
{ if (name != CL_QUEUE_PROPERTIES || size < sizeof(cl_command_queue_properties)) return CL_INVALID_VALUE;
  *static_cast<cl_command_queue_properties *>(value) = 0u;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseCommandQueue(cl_command_queue) { return CL_SUCCESS; }

}

TEST(opencl_backend_shares, closing_a_share_forgets_the_host_address_a_map_of_its_memory_answered)
{ fake = FakeCl{};
  Lines lines;
  OpenClBackend backend(lines.log);
  CHECK_STATUS((av::OpenClBackendProbe{backend}.share(imported(), gl_objects)), av::Status::ok);
  void *const at = mapped(backend, imported());
  CHECK(at == mapping);
  CHECK(backend.mapping_for(address_of(at), map_bytes) == at);
  CHECK(backend.mapping_for(address_of(at) + map_bytes / 2u, 16u) == mapping + map_bytes / 2u);

  backend.release_object(AV_SHARED_MEMORY, address_of(imported()), gl_objects);
  CHECK(backend.handle_for(av::clproto::HandleKind::mem, address_of(imported())) == nullptr);
  CHECK_EQ(fake.gl_releases, 1u);
  CHECK_EQ(fake.releases, 1u);
  CHECK(backend.mapping_for(address_of(at), 1u) == nullptr);
  CHECK(backend.mapping_for(address_of(at) + map_bytes - 1u, 1u) == nullptr);
  backend.shut_down(); }

TEST(opencl_backend_shares, a_close_naming_other_objects_than_the_share_holds_keeps_its_maps)
{ fake = FakeCl{};
  Lines lines;
  OpenClBackend backend(lines.log);
  CHECK_STATUS((av::OpenClBackendProbe{backend}.share(imported(), gl_objects)), av::Status::ok);
  void *const at = mapped(backend, imported());
  backend.release_object(AV_SHARED_MEMORY, address_of(imported()), gl_objects + 1u);
  CHECK(backend.mapping_for(address_of(at), map_bytes) == at);
  CHECK_EQ(fake.releases, 0u);
  backend.release_object(AV_SHARED_MEMORY, address_of(imported()), gl_objects);
  CHECK(backend.mapping_for(address_of(at), map_bytes) == nullptr);
  backend.shut_down(); }

TEST(opencl_backend_shares, the_guest_s_release_of_its_own_memory_forgets_its_maps_as_closing_a_share_does)
{ fake = FakeCl{};
  Lines lines;
  OpenClBackend backend(lines.log);
  backend.made(av::clproto::HandleKind::mem, guest_s());
  void *const at = mapped(backend, guest_s());
  CHECK(backend.mapping_for(address_of(at), map_bytes) == at);
  CHECK_EQ(backend.on_clReleaseMemObject(guest_s()), CL_SUCCESS);
  CHECK(backend.mapping_for(address_of(at), 1u) == nullptr);
  backend.released(av::clproto::HandleKind::mem, guest_s());
  backend.shut_down(); }

TEST(opencl_backend_shares, each_read_of_memory_a_share_holds_reaches_the_driver_for_what_the_other_api_wrote_since)
{ fake = FakeCl{};
  Lines lines;
  OpenClBackend backend(lines.log);
  CHECK_STATUS((av::OpenClBackendProbe{backend}.share(imported(), gl_objects)), av::Status::ok);
  std::uint8_t seen[64] = {};
  CHECK_EQ(backend.on_clEnqueueReadBuffer(queue(), imported(), CL_TRUE, 0u, sizeof seen, seen, 0u, nullptr, nullptr),
           CL_SUCCESS);
  CHECK_EQ(seen[0], 1u);
  CHECK_EQ(backend.on_clEnqueueReadBuffer(queue(), imported(), CL_TRUE, sizeof seen, sizeof seen, seen, 0u, nullptr,
                                          nullptr),
           CL_SUCCESS);
  CHECK_EQ(fake.reads, 2u);
  CHECK_EQ(seen[sizeof seen - 1u], 2u);
  backend.release_object(AV_SHARED_MEMORY, address_of(imported()), gl_objects);
  backend.shut_down(); }

TEST(opencl_backend_shares, the_session_s_own_buffer_is_still_read_ahead_once_and_served_from_the_copy)
{ fake = FakeCl{};
  Lines lines;
  OpenClBackend backend(lines.log);
  backend.made(av::clproto::HandleKind::command_queue, queue());
  backend.made(av::clproto::HandleKind::mem, guest_s());
  std::uint8_t seen[64] = {};
  CHECK_EQ(backend.on_clEnqueueReadBuffer(queue(), guest_s(), CL_TRUE, 0u, sizeof seen, seen, 0u, nullptr, nullptr),
           CL_SUCCESS);
  CHECK_EQ(backend.on_clEnqueueReadBuffer(queue(), guest_s(), CL_TRUE, sizeof seen, sizeof seen, seen, 0u, nullptr,
                                          nullptr),
           CL_SUCCESS);
  CHECK_EQ(fake.reads, 1u);
  CHECK_EQ(seen[0], 1u);
  backend.released(av::clproto::HandleKind::mem, guest_s());
  backend.released(av::clproto::HandleKind::command_queue, queue());
  backend.shut_down(); }

TEST(opencl_backend_shares, with_a_second_queue_whose_work_may_still_write_the_buffer_each_read_reaches_the_driver)
{ fake = FakeCl{};
  Lines lines;
  OpenClBackend backend(lines.log);
  backend.made(av::clproto::HandleKind::command_queue, queue());
  backend.made(av::clproto::HandleKind::command_queue, second_queue());
  backend.made(av::clproto::HandleKind::mem, guest_s());
  std::uint8_t seen[64] = {};
  CHECK_EQ(backend.on_clEnqueueReadBuffer(queue(), guest_s(), CL_TRUE, 0u, sizeof seen, seen, 0u, nullptr, nullptr),
           CL_SUCCESS);
  CHECK_EQ(backend.on_clEnqueueReadBuffer(queue(), guest_s(), CL_TRUE, sizeof seen, sizeof seen, seen, 0u, nullptr,
                                          nullptr),
           CL_SUCCESS);
  CHECK_EQ(fake.reads, 2u);
  CHECK_EQ(seen[0], 2u);
  backend.released(av::clproto::HandleKind::mem, guest_s());
  backend.released(av::clproto::HandleKind::command_queue, second_queue());
  backend.released(av::clproto::HandleKind::command_queue, queue());
  backend.shut_down(); }
