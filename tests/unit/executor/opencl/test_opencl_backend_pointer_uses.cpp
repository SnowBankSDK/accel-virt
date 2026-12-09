#include "core/log/driver_log.hpp"
#include "executor/executor_log.hpp"
#include "executor/monotonic_clock.hpp"
#include "executor/opencl/opencl_backend.hpp"
#include "executor/teardown_budget.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <CL/cl.h>

#include <cstdint>

using av::OpenClBackend;
using av::clproto::HandleKind;

namespace {

constexpr std::uint32_t fake_objects = 64u;
constexpr std::uint32_t fake_events = 64u;
constexpr std::uint32_t most_waits = 8u;
constexpr std::size_t   map_bytes = 256u;

struct FakeEvent {
    cl_int     status = CL_QUEUED;
    int        references = 0;
    FakeEvent *gate = nullptr;
};

struct Callback {
    cl_event event = nullptr;
    void(CL_CALLBACK *notify)(cl_event, cl_int, void *) = nullptr;
    void *user_data = nullptr;
};

constexpr std::uint32_t most_callbacks = 16u;

struct FakeCl {
    int            references[fake_objects] = {};
    FakeEvent      events[fake_events];
    std::uint32_t  made_events = 0u;
    cl_int         enqueue_answer = CL_SUCCESS;
    cl_int         event_retain = CL_SUCCESS;
    std::uint32_t  svm_frees = 0u;
    void          *last_svm_free = nullptr;
    std::uint32_t  waits = 0u;
    cl_event       unmap_waited[most_waits] = {};
    cl_uint        unmap_waits = 0u;
    bool           enqueued_with_event = false;
    FakeEvent     *commanded = nullptr;
    std::uintptr_t next = 0x1000u;
    std::uint8_t   mapping[map_bytes] = {};
    Callback       callbacks[most_callbacks];
    std::uint32_t  watched = 0u;
    int            flushes = 0;
    cl_int         user_status = CL_SUCCESS;
};

FakeCl        fake;
std::uint32_t woken = 0u;

void wake(void *) { woken++; }

void reached(Callback &callback)
{
    callback.notify(callback.event, CL_COMPLETE, callback.user_data);
    callback.notify = nullptr;
}

// Runs the callback the executor set on `event`, as the driver does once the command has run.
void complete(FakeEvent &event)
{
    event.status = CL_COMPLETE;
    for (std::uint32_t at = 0u; at < fake.watched && at < most_callbacks; at++)
        if (fake.callbacks[at].event == reinterpret_cast<cl_event>(&event) && fake.callbacks[at].notify != nullptr)
            reached(fake.callbacks[at]);
}

// The commands a test left queued run as it ends, and the driver runs the callbacks the backend set on them, so no
// registration is still the driver's when the backend ends.
void complete_what_is_left()
{
    for (std::uint32_t at = 0u; at < fake.watched && at < most_callbacks; at++)
        if (fake.callbacks[at].notify != nullptr) reached(fake.callbacks[at]);
}

std::uint32_t watches_of(FakeEvent &event)
{
    std::uint32_t watches = 0u;
    for (std::uint32_t at = 0u; at < fake.watched && at < most_callbacks; at++)
        if (fake.callbacks[at].event == reinterpret_cast<cl_event>(&event)) watches++;
    return watches;
}

std::uint32_t slot_of(const void *object)
{
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(object) / 0x10u) % fake_objects;
}

void *made()
{
    fake.next += 0x10u;
    void *const object = reinterpret_cast<void *>(fake.next);
    fake.references[slot_of(object)] = 1;
    return object;
}

int references(const void *object) { return fake.references[slot_of(object)]; }

FakeEvent &as_fake(cl_event event) { return *reinterpret_cast<FakeEvent *>(event); }

cl_int answer(cl_event *event)
{
    fake.enqueued_with_event = event != nullptr;
    if (fake.enqueue_answer != CL_SUCCESS) return fake.enqueue_answer;
    if (event == nullptr) return CL_SUCCESS;
    FakeEvent &made_event = fake.events[fake.made_events++];
    made_event.references = 1;
    fake.commanded = &made_event;
    *event = reinterpret_cast<cl_event>(&made_event);
    return CL_SUCCESS;
}

FakeEvent &last_event() { return *fake.commanded; }
cl_event   event_of(FakeEvent &event) { return reinterpret_cast<cl_event>(&event); }

struct Lines {
    Lines() : sink(), executor(sink), log(executor.opencl()) {}

    av::RecordingLog sink;
    av::ExecutorLog  executor;
    av::DriverLog   &log;
};

class Rig {
public:
    Rig() : lines_(), backend_(lines_.log), kernel_(nullptr), context_(nullptr), queue_(nullptr)
    { fake = FakeCl{};
      woken = 0u;
      kernel_ = static_cast<cl_kernel>(made());
      context_ = static_cast<cl_context>(made());
      queue_ = static_cast<cl_command_queue>(made());
      backend_.made(HandleKind::kernel, kernel_);
      backend_.bind_signal(&wake, nullptr); }
    ~Rig()
    { backend_.shut_down();
      complete_what_is_left(); }
    Rig(const Rig &) = delete;
    Rig &operator=(const Rig &) = delete;

    OpenClBackend   &backend() { return backend_; }
    cl_kernel        kernel() const { return kernel_; }
    cl_command_queue queue() const { return queue_; }
    cl_context       context() const { return context_; }

    void *block()
    { void *const allocated = backend_.on_clSVMAlloc(context_, 0u, 4096u, 0u);
      CHECK(allocated != nullptr);
      return allocated; }

    cl_int launch(cl_event *event)
    { const size_t global = 64u;
      return backend_.on_clEnqueueNDRangeKernel(queue_, kernel_, 1u, nullptr, &global, nullptr, 0u, nullptr, event); }

    void guest_frees(void *allocated) { backend_.on_clSVMFree(context_, allocated); }

private:
    Lines            lines_;
    OpenClBackend    backend_;
    cl_kernel        kernel_;
    cl_context       context_;
    cl_command_queue queue_;
};

}

extern "C" {

CL_API_ENTRY cl_int CL_API_CALL clSetKernelArgSVMPointer(cl_kernel, cl_uint, const void *) { return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clSetKernelExecInfo(cl_kernel, cl_kernel_exec_info, size_t, const void *)
{ return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseKernel(cl_kernel kernel)
{ fake.references[slot_of(kernel)]--;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clRetainMemObject(cl_mem memobj)
{ fake.references[slot_of(memobj)]++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseMemObject(cl_mem memobj)
{ fake.references[slot_of(memobj)]--;
  return CL_SUCCESS; }

CL_API_ENTRY void *CL_API_CALL clSVMAlloc(cl_context, cl_svm_mem_flags, size_t, cl_uint)
{ fake.next += 0x1000u;
  return reinterpret_cast<void *>(fake.next); }

CL_API_ENTRY void CL_API_CALL clSVMFree(cl_context, void *svm_pointer)
{ fake.svm_frees++;
  fake.last_svm_free = svm_pointer; }

CL_API_ENTRY cl_int CL_API_CALL clRetainContext(cl_context context)
{ fake.references[slot_of(context)]++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseContext(cl_context context)
{ fake.references[slot_of(context)]--;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clRetainCommandQueue(cl_command_queue queue)
{ fake.references[slot_of(queue)]++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseCommandQueue(cl_command_queue queue)
{ fake.references[slot_of(queue)]--;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clFlush(cl_command_queue)
{ fake.flushes++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clSetEventCallback(cl_event event, cl_int,
                                                   void(CL_CALLBACK *notify)(cl_event, cl_int, void *), void *user_data)
{ fake.callbacks[fake.watched++ % most_callbacks] = Callback{event, notify, user_data};
  return CL_SUCCESS; }

CL_API_ENTRY cl_event CL_API_CALL clCreateUserEvent(cl_context, cl_int *errcode_ret)
{ FakeEvent &gate = fake.events[fake.made_events++];
  gate.references = 1;
  gate.status = CL_SUBMITTED;
  if (errcode_ret != nullptr) *errcode_ret = CL_SUCCESS;
  return reinterpret_cast<cl_event>(&gate); }

// A command gated on a user event the guest left pending ends with the error the event was failed with.
CL_API_ENTRY cl_int CL_API_CALL clSetUserEventStatus(cl_event event, cl_int status)
{ fake.user_status = status;
  as_fake(event).status = status;
  for (FakeEvent &gated : fake.events)
      if (gated.gate == &as_fake(event)) gated.status = status;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clFinish(cl_command_queue)
{ fake.waits++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clWaitForEvents(cl_uint, const cl_event *)
{ fake.waits++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueMarkerWithWaitList(cl_command_queue, cl_uint, const cl_event *,
                                                            cl_event *event)
{ FakeEvent &marker = fake.events[fake.made_events++];
  marker.references = 1;
  marker.status = CL_COMPLETE;
  *event = reinterpret_cast<cl_event>(&marker);
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clGetEventInfo(cl_event event, cl_event_info asked, size_t, void *value, size_t *)
{ if (asked == CL_EVENT_COMMAND_QUEUE) *static_cast<cl_command_queue *>(value) = reinterpret_cast<cl_command_queue>(&fake);
  else *static_cast<cl_int *>(value) = as_fake(event).status;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clRetainEvent(cl_event event)
{ if (fake.event_retain != CL_SUCCESS) return fake.event_retain;
  as_fake(event).references++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseEvent(cl_event event)
{ as_fake(event).references--;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueNDRangeKernel(cl_command_queue, cl_kernel, cl_uint, const size_t *,
                                                       const size_t *, const size_t *, cl_uint waits,
                                                       const cl_event *wait_list, cl_event *event)
{ const cl_int answered = answer(event);
  if (answered == CL_SUCCESS && event != nullptr && waits != 0u) last_event().gate = &as_fake(wait_list[0]);
  return answered; }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueTask(cl_command_queue, cl_kernel, cl_uint, const cl_event *, cl_event *event)
{ return answer(event); }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueSVMMemcpy(cl_command_queue, cl_bool, void *, const void *, size_t, cl_uint,
                                                   const cl_event *, cl_event *event)
{ return answer(event); }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueSVMMemFill(cl_command_queue, void *, const void *, size_t, size_t, cl_uint,
                                                    const cl_event *, cl_event *event)
{ return answer(event); }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueSVMMap(cl_command_queue, cl_bool, cl_map_flags, void *, size_t, cl_uint,
                                                const cl_event *, cl_event *event)
{ return answer(event); }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueSVMUnmap(cl_command_queue, void *, cl_uint, const cl_event *, cl_event *event)
{ return answer(event); }

CL_API_ENTRY void *CL_API_CALL clEnqueueMapBuffer(cl_command_queue, cl_mem, cl_bool, cl_map_flags, size_t, size_t,
                                                  cl_uint, const cl_event *, cl_event *, cl_int *errcode_ret)
{ if (errcode_ret != nullptr) *errcode_ret = CL_SUCCESS;
  return fake.mapping; }

CL_API_ENTRY cl_int CL_API_CALL clEnqueueUnmapMemObject(cl_command_queue, cl_mem, void *, cl_uint count,
                                                        const cl_event *waits, cl_event *)
{ fake.unmap_waits = count;
  for (cl_uint at = 0u; at < count && at < most_waits; at++) fake.unmap_waited[at] = waits[at];
  return CL_SUCCESS; }

}

TEST(opencl_backend_pointer_uses, a_block_a_launch_still_uses_is_freed_once_the_launch_has_run_and_the_session_is_woken_for_it)
{ Rig rig;
  void *const block = rig.block();
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, block), CL_SUCCESS);
  CHECK_EQ(rig.launch(nullptr), CL_SUCCESS);
  CHECK(fake.enqueued_with_event);
  FakeEvent &launched = last_event();
  CHECK_EQ(launched.references, 1);
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, nullptr), CL_SUCCESS);
  rig.guest_frees(block);
  CHECK_EQ(fake.svm_frees, 0u);
  CHECK_EQ(watches_of(launched), 0u);
  const int flushed = fake.flushes;
  CHECK(!rig.backend().poll());
  CHECK_EQ(watches_of(launched), 1u);
  CHECK_EQ(fake.flushes, flushed + 1);
  rig.backend().end_batch();
  CHECK(!rig.backend().poll());
  CHECK_EQ(watches_of(launched), 1u);
  CHECK_EQ(fake.svm_frees, 0u);
  complete(launched);
  CHECK_EQ(woken, 1u);
  CHECK(!rig.backend().poll());
  CHECK_EQ(fake.svm_frees, 1u);
  CHECK(fake.last_svm_free == block);
  CHECK_EQ(launched.references, 0);
  CHECK_EQ(fake.waits, 0u); }

TEST(opencl_backend_pointer_uses, a_launch_holds_the_blocks_its_pointer_list_named_after_the_kernel_is_gone)
{ Rig rig;
  void *const first = rig.block();
  void *const second = rig.block();
  void *const both[2] = {first, second};
  CHECK_EQ(rig.backend().on_clSetKernelExecInfo(rig.kernel(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof both, both),
           CL_SUCCESS);
  cl_event given = nullptr;
  const cl_uint none = 0u;
  CHECK_EQ(rig.backend().on_clEnqueueTask(rig.queue(), rig.kernel(), none, nullptr, &given), CL_SUCCESS);
  CHECK(given != nullptr);
  CHECK_EQ(as_fake(given).references, 3);
  rig.backend().released(HandleKind::kernel, rig.kernel());
  rig.guest_frees(first);
  rig.guest_frees(second);
  rig.backend().end_batch();
  CHECK_EQ(fake.svm_frees, 0u);
  as_fake(given).status = CL_COMPLETE;
  rig.backend().end_batch();
  CHECK_EQ(fake.svm_frees, 2u);
  CHECK_EQ(as_fake(given).references, 1); }

TEST(opencl_backend_pointer_uses, a_launch_of_a_kernel_that_names_no_block_hands_the_guest_s_event_straight_through)
{ Rig rig;
  CHECK_EQ(rig.launch(nullptr), CL_SUCCESS);
  CHECK(!fake.enqueued_with_event);
  cl_event given = nullptr;
  CHECK_EQ(rig.launch(&given), CL_SUCCESS);
  CHECK(given != nullptr);
  CHECK_EQ(as_fake(given).references, 1);
  CHECK(!rig.backend().poll()); }

TEST(opencl_backend_pointer_uses, a_launch_on_a_queue_the_guest_released_holds_its_block_and_the_drain_waits_for_it)
{ Rig rig;
  void *const block = rig.block();
  rig.backend().made(HandleKind::command_queue, rig.queue());
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, block), CL_SUCCESS);
  CHECK_EQ(rig.launch(nullptr), CL_SUCCESS);
  FakeEvent &launched = last_event();
  CHECK_EQ(rig.backend().on_clReleaseCommandQueue(rig.queue()), CL_SUCCESS);
  rig.backend().released(HandleKind::command_queue, rig.queue());
  rig.backend().released(HandleKind::kernel, rig.kernel());
  rig.guest_frees(block);
  CHECK_EQ(fake.svm_frees, 0u);
  av::MonotonicClock clock;
  av::TeardownBudget spent(clock, 0u);
  CHECK(!rig.backend().drain(spent));
  CHECK_EQ(fake.svm_frees, 0u);
  launched.status = CL_COMPLETE;
  av::TeardownBudget again(clock, 0u);
  CHECK(rig.backend().drain(again));
  CHECK_EQ(fake.svm_frees, 1u);
  CHECK_EQ(fake.waits, 0u); }

TEST(opencl_backend_pointer_uses, every_svm_command_holds_the_block_it_reaches_until_it_has_run)
{ Rig rig;
  const std::uint8_t pattern[4] = {};
  for (int command = 0; command < 4; command++) {
      void *const block = rig.block();
      void *const other = rig.block();
      cl_event given = nullptr;
      cl_int   enqueued = CL_INVALID_VALUE;
      if (command == 0)
          enqueued = rig.backend().on_clEnqueueSVMMemcpy(rig.queue(), CL_FALSE, other, block, 64u, 0u, nullptr, &given);
      if (command == 1)
          enqueued = rig.backend().on_clEnqueueSVMMemFill(rig.queue(), block, pattern, sizeof pattern, 64u, 0u, nullptr,
                                                          &given);
      if (command == 2)
          enqueued = rig.backend().on_clEnqueueSVMMap(rig.queue(), CL_FALSE, CL_MAP_READ, block, 64u, 0u, nullptr,
                                                      &given);
      if (command == 3)
          enqueued = rig.backend().on_clEnqueueSVMUnmap(rig.queue(), block, 0u, nullptr, &given);
      CHECK_EQ(enqueued, CL_SUCCESS);
      CHECK(given != nullptr);
      if (given == nullptr) return;
      rig.guest_frees(block);
      rig.backend().end_batch();
      CHECK(fake.last_svm_free != block);
      as_fake(given).status = CL_COMPLETE;
      rig.backend().end_batch();
      CHECK(fake.last_svm_free == block);
      CHECK_EQ(as_fake(given).references, 1);
      rig.guest_frees(other);
  } }

TEST(opencl_backend_pointer_uses, a_copy_the_guest_wants_no_event_for_leaves_none_behind_once_it_has_run)
{ Rig rig;
  void *const block = rig.block();
  void *const other = rig.block();
  CHECK_EQ(rig.backend().on_clEnqueueSVMMemcpy(rig.queue(), CL_FALSE, other, block, 64u, 0u, nullptr, nullptr),
           CL_SUCCESS);
  FakeEvent &copied = last_event();
  CHECK_EQ(copied.references, 2);
  copied.status = CL_COMPLETE;
  rig.backend().end_batch();
  CHECK_EQ(copied.references, 0); }

TEST(opencl_backend_pointer_uses, a_command_the_driver_refused_holds_nothing)
{ Rig rig;
  void *const block = rig.block();
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, block), CL_SUCCESS);
  fake.enqueue_answer = CL_OUT_OF_RESOURCES;
  CHECK_EQ(rig.launch(nullptr), CL_OUT_OF_RESOURCES);
  CHECK_EQ(rig.backend().on_clEnqueueSVMMemFill(rig.queue(), block, &fake, 1u, 64u, 0u, nullptr, nullptr),
           CL_OUT_OF_RESOURCES);
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, nullptr), CL_SUCCESS);
  rig.guest_frees(block);
  CHECK_EQ(fake.svm_frees, 1u); }

TEST(opencl_backend_pointer_uses, a_block_whose_launch_cannot_be_watched_is_kept_until_the_session_ends)
{ Rig rig;
  void *const block = rig.block();
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, block), CL_SUCCESS);
  fake.event_retain = CL_OUT_OF_HOST_MEMORY;
  CHECK_EQ(rig.launch(nullptr), CL_SUCCESS);
  last_event().status = CL_COMPLETE;
  rig.backend().released(HandleKind::kernel, rig.kernel());
  rig.guest_frees(block);
  CHECK(!rig.backend().poll());
  CHECK_EQ(fake.watched, 0u);
  CHECK_EQ(fake.svm_frees, 0u);
  av::MonotonicClock clock;
  av::TeardownBudget spent(clock, 0u);
  CHECK(!rig.backend().drain(spent));
  CHECK_EQ(fake.svm_frees, 0u); }

TEST(opencl_backend_pointer_uses, a_copy_through_a_mapping_holds_its_buffer_and_the_unmap_waits_for_the_copy)
{ Rig rig;
  cl_mem const buffer = static_cast<cl_mem>(made());
  rig.backend().made(HandleKind::mem, buffer);
  cl_int      error = CL_INVALID_VALUE;
  void *const mapped = rig.backend().on_clEnqueueMapBuffer(rig.queue(), buffer, CL_TRUE, CL_MAP_READ, 0u, map_bytes,
                                                           0u, nullptr, nullptr, &error);
  CHECK(mapped == fake.mapping);
  void *const block = rig.block();
  CHECK_EQ(rig.backend().on_clEnqueueSVMMemcpy(rig.queue(), CL_FALSE, block, mapped, 64u, 0u, nullptr, nullptr),
           CL_SUCCESS);
  FakeEvent &copied = last_event();
  CHECK_EQ(references(buffer), 2);
  const cl_event guest_s[1] = {event_of(fake.events[fake_events - 1u])};
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), buffer, mapped, 1u, guest_s, nullptr), CL_SUCCESS);
  CHECK_EQ(fake.unmap_waits, 2u);
  CHECK(fake.unmap_waited[0] == guest_s[0]);
  CHECK(fake.unmap_waited[1] == event_of(copied));
  CHECK_EQ(rig.backend().on_clReleaseMemObject(buffer), CL_SUCCESS);
  rig.backend().released(HandleKind::mem, buffer);
  CHECK_EQ(references(buffer), 1);
  rig.backend().end_batch();
  CHECK_EQ(references(buffer), 1);
  copied.status = CL_COMPLETE;
  rig.backend().end_batch();
  CHECK_EQ(references(buffer), 0);
  fake.unmap_waits = 99u;
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), buffer, mapped, 0u, nullptr, nullptr),
           CL_INVALID_VALUE);
  CHECK_EQ(fake.unmap_waits, 99u); }

TEST(opencl_backend_pointer_uses, an_unmap_behind_a_copy_it_cannot_wait_for_is_refused_and_the_mapping_kept)
{ Rig rig;
  cl_mem const buffer = static_cast<cl_mem>(made());
  rig.backend().made(HandleKind::mem, buffer);
  cl_int      error = CL_INVALID_VALUE;
  void *const mapped = rig.backend().on_clEnqueueMapBuffer(rig.queue(), buffer, CL_TRUE, CL_MAP_READ, 0u, map_bytes,
                                                           0u, nullptr, nullptr, &error);
  void *const block = rig.block();
  fake.event_retain = CL_OUT_OF_HOST_MEMORY;
  CHECK_EQ(rig.backend().on_clEnqueueSVMMemcpy(rig.queue(), CL_FALSE, mapped, block, 64u, 0u, nullptr, nullptr),
           CL_SUCCESS);
  fake.unmap_waits = 99u;
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), buffer, mapped, 0u, nullptr, nullptr),
           CL_OUT_OF_RESOURCES);
  CHECK_EQ(fake.unmap_waits, 99u);
  CHECK(rig.backend().mapping_for(reinterpret_cast<std::uintptr_t>(mapped), 1u) == mapped); }

TEST(opencl_backend_pointer_uses, an_unmap_of_a_pointer_its_buffer_did_not_map_is_refused_and_reaches_no_driver)
{ Rig rig;
  cl_mem const buffer = static_cast<cl_mem>(made());
  cl_mem const other = static_cast<cl_mem>(made());
  rig.backend().made(HandleKind::mem, buffer);
  rig.backend().made(HandleKind::mem, other);
  cl_int            error = CL_INVALID_VALUE;
  std::uint8_t *const mapped = static_cast<std::uint8_t *>(rig.backend().on_clEnqueueMapBuffer(
      rig.queue(), buffer, CL_TRUE, CL_MAP_READ, 0u, map_bytes, 0u, nullptr, nullptr, &error));
  CHECK(mapped == fake.mapping);
  fake.unmap_waits = 99u;
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), other, mapped, 0u, nullptr, nullptr),
           CL_INVALID_VALUE);
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), buffer, mapped + 1, 0u, nullptr, nullptr),
           CL_INVALID_VALUE);
  CHECK_EQ(fake.unmap_waits, 99u);
  CHECK(rig.backend().mapping_for(reinterpret_cast<std::uintptr_t>(mapped), 1u) == mapped);
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), buffer, mapped, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK(rig.backend().mapping_for(reinterpret_cast<std::uintptr_t>(mapped), 1u) == nullptr); }

TEST(opencl_backend_pointer_uses, a_copy_through_a_pointer_two_buffers_mapped_holds_both_and_each_unmap_waits_for_it)
{ Rig rig;
  cl_mem const buffer = static_cast<cl_mem>(made());
  cl_mem const sub = static_cast<cl_mem>(made());
  rig.backend().made(HandleKind::mem, buffer);
  rig.backend().made(HandleKind::mem, sub);
  cl_int      error = CL_INVALID_VALUE;
  void *const mapped = rig.backend().on_clEnqueueMapBuffer(rig.queue(), buffer, CL_TRUE, CL_MAP_READ, 0u, map_bytes,
                                                           0u, nullptr, nullptr, &error);
  CHECK(rig.backend().on_clEnqueueMapBuffer(rig.queue(), sub, CL_TRUE, CL_MAP_READ, 0u, map_bytes / 2u, 0u, nullptr,
                                            nullptr, &error) == mapped);
  void *const block = rig.block();
  CHECK_EQ(rig.backend().on_clEnqueueSVMMemcpy(rig.queue(), CL_FALSE, block, mapped, 64u, 0u, nullptr, nullptr),
           CL_SUCCESS);
  FakeEvent &copied = last_event();
  CHECK_EQ(references(buffer), 2);
  CHECK_EQ(references(sub), 2);
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), sub, mapped, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK_EQ(fake.unmap_waits, 1u);
  CHECK(fake.unmap_waited[0] == event_of(copied));
  CHECK(rig.backend().mapping_for(reinterpret_cast<std::uintptr_t>(mapped), map_bytes) == mapped);
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), sub, mapped, 0u, nullptr, nullptr), CL_INVALID_VALUE);
  fake.unmap_waits = 0u;
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), buffer, mapped, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK_EQ(fake.unmap_waits, 1u);
  CHECK(fake.unmap_waited[0] == event_of(copied));
  copied.status = CL_COMPLETE;
  rig.backend().end_batch();
  CHECK_EQ(references(buffer), 1);
  CHECK_EQ(references(sub), 1); }

TEST(opencl_backend_pointer_uses, a_copy_through_a_pointer_only_one_buffer_mapped_holds_that_buffer_alone)
{ Rig rig;
  cl_mem const buffer = static_cast<cl_mem>(made());
  cl_mem const sub = static_cast<cl_mem>(made());
  rig.backend().made(HandleKind::mem, buffer);
  rig.backend().made(HandleKind::mem, sub);
  cl_int               error = CL_INVALID_VALUE;
  std::uint8_t *const mapped = static_cast<std::uint8_t *>(rig.backend().on_clEnqueueMapBuffer(
      rig.queue(), buffer, CL_TRUE, CL_MAP_READ, 0u, map_bytes, 0u, nullptr, nullptr, &error));
  CHECK(rig.backend().on_clEnqueueMapBuffer(rig.queue(), sub, CL_TRUE, CL_MAP_READ, 0u, 16u, 0u, nullptr, nullptr,
                                            &error) == mapped);
  void *const block = rig.block();
  CHECK_EQ(rig.backend().on_clEnqueueSVMMemcpy(rig.queue(), CL_FALSE, mapped + 32, block, 64u, 0u, nullptr, nullptr),
           CL_SUCCESS);
  CHECK_EQ(references(buffer), 2);
  CHECK_EQ(references(sub), 1);
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), sub, mapped, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK_EQ(fake.unmap_waits, 0u); }

TEST(opencl_backend_pointer_uses, a_buffer_a_copy_holds_is_let_go_once_the_copy_has_run_without_waiting_for_another_batch)
{ Rig rig;
  cl_mem const buffer = static_cast<cl_mem>(made());
  rig.backend().made(HandleKind::mem, buffer);
  cl_int      error = CL_INVALID_VALUE;
  void *const mapped = rig.backend().on_clEnqueueMapBuffer(rig.queue(), buffer, CL_TRUE, CL_MAP_READ, 0u, map_bytes,
                                                           0u, nullptr, nullptr, &error);
  void *const block = rig.block();
  CHECK_EQ(rig.backend().on_clEnqueueSVMMemcpy(rig.queue(), CL_FALSE, block, mapped, 64u, 0u, nullptr, nullptr),
           CL_SUCCESS);
  FakeEvent &copied = last_event();
  CHECK_EQ(watches_of(copied), 1u);
  CHECK_EQ(rig.backend().on_clEnqueueUnmapMemObject(rig.queue(), buffer, mapped, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK_EQ(rig.backend().on_clReleaseMemObject(buffer), CL_SUCCESS);
  rig.backend().released(HandleKind::mem, buffer);
  CHECK_EQ(references(buffer), 1);
  CHECK(!rig.backend().poll());
  CHECK_EQ(references(buffer), 1);
  complete(copied);
  CHECK_EQ(woken, 1u);
  CHECK(!rig.backend().poll());
  CHECK_EQ(references(buffer), 0);
  CHECK_EQ(copied.references, 0); }

TEST(opencl_backend_pointer_uses, a_freed_block_under_a_launch_gated_on_a_user_event_costs_no_polling_and_the_drain_fails_the_event_to_free_it)
{ Rig rig;
  void *const block = rig.block();
  cl_int         error = CL_INVALID_VALUE;
  const cl_event gate = rig.backend().on_clCreateUserEvent(rig.context(), &error);
  CHECK_EQ(error, CL_SUCCESS);
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, block), CL_SUCCESS);
  const size_t global = 64u;
  CHECK_EQ(rig.backend().on_clEnqueueNDRangeKernel(rig.queue(), rig.kernel(), 1u, nullptr, &global, nullptr, 1u, &gate,
                                                   nullptr),
           CL_SUCCESS);
  FakeEvent &launched = last_event();
  CHECK(launched.gate == &as_fake(gate));
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, nullptr), CL_SUCCESS);
  rig.guest_frees(block);
  rig.backend().end_batch();
  CHECK_EQ(watches_of(launched), 1u);
  CHECK(!rig.backend().poll());
  CHECK_EQ(fake.svm_frees, 0u);
  av::MonotonicClock clock;
  av::TeardownBudget budget(clock, 1000000000u);
  CHECK(rig.backend().drain(budget));
  CHECK_EQ(fake.user_status, CL_INVALID_OPERATION);
  CHECK_EQ(launched.status, CL_INVALID_OPERATION);
  CHECK_EQ(fake.svm_frees, 1u);
  CHECK(fake.last_svm_free == block);
  CHECK_EQ(launched.references, 0); }

TEST(opencl_backend_pointer_uses, a_block_two_launches_of_an_out_of_order_queue_use_is_freed_only_once_both_have_run_in_either_order)
{ Rig rig;
  void *const block = rig.block();
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, block), CL_SUCCESS);
  CHECK_EQ(rig.launch(nullptr), CL_SUCCESS);
  FakeEvent &first = last_event();
  CHECK_EQ(rig.launch(nullptr), CL_SUCCESS);
  FakeEvent &second = last_event();
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, nullptr), CL_SUCCESS);
  rig.guest_frees(block);
  CHECK(!rig.backend().poll());
  CHECK_EQ(watches_of(first), 1u);
  CHECK_EQ(watches_of(second), 1u);
  complete(second);
  CHECK(!rig.backend().poll());
  CHECK_EQ(fake.svm_frees, 0u);
  CHECK_EQ(second.references, 0);
  CHECK_EQ(first.references, 1);
  complete(first);
  CHECK_EQ(woken, 2u);
  CHECK(!rig.backend().poll());
  CHECK_EQ(fake.svm_frees, 1u);
  CHECK_EQ(first.references, 0); }
