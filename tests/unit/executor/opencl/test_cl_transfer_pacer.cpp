#include "executor/gpu_work_window.hpp"
#include "executor/opencl/cl_transfer_pacer.hpp"
#include "harness/framework/test_registry.hpp"

#include <CL/cl.h>
#include <cstdint>

using av::ClTransferPacer;
using av::GpuWorkWindow;

namespace {

constexpr std::uint32_t most_markers = 8u;

struct FakeMarker {
    int      references = 0;
    unsigned waited = 0u;
};

FakeMarker    markers[most_markers];
std::uint32_t made = 0u;
std::uint32_t flushes = 0u;
std::uint32_t waits = 0u;
cl_int        marker_answer = CL_SUCCESS;

void forget_markers()
{
    for (FakeMarker &marker : markers) marker = FakeMarker();
    made = 0u;
    flushes = 0u;
    waits = 0u;
    marker_answer = CL_SUCCESS;
}

cl_command_queue queue() { return reinterpret_cast<cl_command_queue>(std::uintptr_t{0x10u}); }

FakeMarker &fake(cl_event event) { return *reinterpret_cast<FakeMarker *>(event); }

}

extern "C" cl_int clEnqueueMarkerWithWaitList(cl_command_queue, cl_uint, const cl_event *, cl_event *event)
{
    if (made == most_markers) return CL_OUT_OF_RESOURCES;
    if (marker_answer != CL_SUCCESS) return marker_answer;
    FakeMarker &marker = markers[made++];
    marker.references = 1;
    *event = reinterpret_cast<cl_event>(&marker);
    return CL_SUCCESS;
}

extern "C" cl_int clFlush(cl_command_queue)
{
    flushes++;
    return CL_SUCCESS;
}

extern "C" cl_int clWaitForEvents(cl_uint count, const cl_event *events)
{
    for (cl_uint at = 0u; at < count; at++) fake(events[at]).waited++;
    waits++;
    return CL_SUCCESS;
}

extern "C" cl_int clReleaseEvent(cl_event event)
{
    fake(event).references--;
    return CL_SUCCESS;
}

TEST(cl_transfer_pacer, transfers_below_the_window_queue_no_marker)
{ forget_markers();
  ClTransferPacer pacer;
  pacer.transferred(queue(), GpuWorkWindow::window_bytes - 1u);
  CHECK_EQ(made, 0u);
  CHECK_EQ(flushes, 0u);
  CHECK_EQ(waits, 0u); }

TEST(cl_transfer_pacer, the_first_full_window_queues_and_flushes_a_marker_without_waiting)
{ forget_markers();
  ClTransferPacer pacer;
  pacer.transferred(queue(), GpuWorkWindow::window_bytes / 2u);
  pacer.transferred(queue(), GpuWorkWindow::window_bytes / 2u);
  CHECK_EQ(made, 1u);
  CHECK_EQ(flushes, 1u);
  CHECK_EQ(waits, 0u);
  CHECK_EQ(markers[0].references, 1); }

TEST(cl_transfer_pacer, each_later_window_waits_for_the_marker_of_the_one_before_and_lets_it_go)
{ forget_markers();
  ClTransferPacer pacer;
  pacer.transferred(queue(), GpuWorkWindow::window_bytes);
  pacer.transferred(queue(), GpuWorkWindow::window_bytes - 1u);
  CHECK_EQ(made, 1u);
  pacer.transferred(queue(), 1u);
  CHECK_EQ(made, 2u);
  CHECK_EQ(markers[0].waited, 1u);
  CHECK_EQ(markers[0].references, 0);
  CHECK_EQ(markers[1].waited, 0u);
  CHECK_EQ(markers[1].references, 1);
  pacer.transferred(queue(), GpuWorkWindow::window_bytes);
  CHECK_EQ(markers[1].waited, 1u);
  CHECK_EQ(markers[1].references, 0);
  CHECK_EQ(waits, 2u); }

TEST(cl_transfer_pacer, a_refused_marker_leaves_nothing_to_wait_for_next_time)
{ forget_markers();
  ClTransferPacer pacer;
  marker_answer = CL_OUT_OF_RESOURCES;
  pacer.transferred(queue(), GpuWorkWindow::window_bytes);
  CHECK_EQ(flushes, 1u);
  marker_answer = CL_SUCCESS;
  pacer.transferred(queue(), GpuWorkWindow::window_bytes);
  CHECK_EQ(made, 1u);
  CHECK_EQ(waits, 0u); }

TEST(cl_transfer_pacer, stop_lets_go_of_the_last_marker_and_starts_a_fresh_window)
{ forget_markers();
  {
      ClTransferPacer pacer;
      pacer.transferred(queue(), GpuWorkWindow::window_bytes);
      pacer.transferred(queue(), GpuWorkWindow::window_bytes - 1u);
      pacer.stop();
      CHECK_EQ(markers[0].references, 0);
      CHECK_EQ(markers[0].waited, 0u);
      pacer.transferred(queue(), 1u);
      CHECK_EQ(made, 1u);
      pacer.transferred(queue(), GpuWorkWindow::window_bytes - 1u);
      CHECK_EQ(made, 2u);
      CHECK_EQ(waits, 0u);
  }
  CHECK_EQ(markers[1].references, 0); }
