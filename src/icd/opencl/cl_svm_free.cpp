#include "icd/opencl/cl_svm_free.hpp"

#include "core/platform/thread_lock.hpp"
#include "core/platform/thread_lock_hold.hpp"
#include "core/trace/function_scope.hpp"
#include "icd/opencl/cl_icd_root.hpp"
#include "proto/generated/opencl/cl_dispatch_client.h"

namespace av::clicd {

ClSvmFree::ClSvmFree(BlockSource &memory, ObjectPool<ClSvmFree> &home, ThreadLock &lock, ClIcdRoot &root)
    : home_(home), lock_(lock), root_(root), pointers_(memory, Pool::paged), queue_(nullptr), context_(nullptr),
      freed_(nullptr), user_data_(nullptr), wire_(nullptr), done_(0u)
{
    AV_SCOPE("ClSvmFree::ClSvmFree");
}

// The application may reuse its array once clEnqueueSVMFree returns, so the pointers are copied.
Status ClSvmFree::take(cl_command_queue queue, cl_context context, void *const *pointers, uint32_t count, Freed freed,
                       void *user_data)
{
    AV_SCOPE("ClSvmFree::take");
    if (pointers == nullptr || count == 0u || pointers_.size() != 0u) return Status::invalid_parameter;
    const Status room = pointers_.resize(count, nullptr);
    if (room != Status::ok) return room;
    for (uint32_t index = 0u; index < count; ++index) pointers_.at(index) = pointers[index];
    queue_ = queue;
    context_ = context;
    freed_ = freed;
    user_data_ = user_data;
    return Status::ok;
}

void ClSvmFree::gate(ClientTransport &wire, uint64_t done)
{
    AV_SCOPE("ClSvmFree::gate");
    wire_ = &wire;
    done_ = done;
}

// The marker behind the command's wait list reached status: a command that ran hands its pointers back, and either
// way the gate ends with the same status, so nothing queued behind the command waits for ever.
void ClSvmFree::complete(cl_int status)
{
    AV_SCOPE("ClSvmFree::complete");
    if (status == CL_COMPLETE) hand_back();
    if (wire_ != nullptr) {
        static_cast<void>(av::clproto::av_clSetUserEventStatus(*wire_, done_, status));
        static_cast<void>(av::clproto::av_clReleaseEvent(*wire_, done_));
    }
    const ThreadLockHold locked(lock_);
    static_cast<void>(home_.destroy(this));
}

void ClSvmFree::hand_back()
{
    AV_SCOPE("ClSvmFree::hand_back");
    if (freed_ != nullptr) {
        freed_(queue_, pointers_.size(), pointers_.begin(), user_data_);
        return;
    }
    for (void *pointer : pointers_) root_.svm_free(context_, pointer);
}

bool ClSvmFree::invariants_hold() const
{
    AV_SCOPE("ClSvmFree::invariants_hold");
    if ((wire_ == nullptr) != (done_ == 0u)) return false;
    if (pointers_.size() == 0u && (queue_ != nullptr || freed_ != nullptr)) return false;
    return pointers_.invariants_hold();
}

}
