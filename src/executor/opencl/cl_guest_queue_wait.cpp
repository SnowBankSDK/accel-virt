#include "executor/opencl/cl_guest_queue_wait.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/gpu_work_window.hpp"
#include "executor/opencl/cl_queue_wait.hpp"
#include "executor/opencl/cl_user_events.hpp"

namespace av {

ClGuestQueueWait::ClGuestQueueWait(ClQueueWait &wait, const ClUserEvents &gates) : wait_(wait), gates_(gates)
{
    AV_SCOPE("ClGuestQueueWait::ClGuestQueueWait");
}

bool ClGuestQueueWait::reached(cl_event event)
{
    AV_SCOPE("ClGuestQueueWait::reached");
    while (!wait_.reached(event, GpuWorkWindow::wait_nanoseconds))
        if (gates_.pending()) return false;
    return true;
}

}
